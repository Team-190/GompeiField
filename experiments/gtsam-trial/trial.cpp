#include <gtsam/geometry/Cal3DS2.h>
#include <gtsam/geometry/PinholeCamera.h>
#include <gtsam/inference/Symbol.h>
#include <gtsam/nonlinear/BatchFixedLagSmoother.h>
#include <gtsam/nonlinear/GncOptimizer.h>
#include <gtsam/nonlinear/IncrementalFixedLagSmoother.h>
#include <gtsam/nonlinear/LevenbergMarquardtOptimizer.h>
#include <gtsam/nonlinear/Marginals.h>
#include <gtsam/nonlinear/PriorFactor.h>
#include <gtsam/slam/BetweenFactor.h>
#include <gtsam/slam/PlanarProjectionFactor.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
using namespace gtsam;
using symbol_shorthand::T;
using symbol_shorthand::X;
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point a) {
  return std::chrono::duration<double, std::milli>(Clock::now() - a).count();
}
static int failures = 0;
static void check(bool ok, const char* what) {
  std::printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}
static const Cal3DS2 K(900, 900, 0, 800, 600, -0.1, 0.02, 0.0005, -0.0003);
// WPILib-style body camera (x forward) to optical axes.
static const Pose3 opt(Rot3(0, 0, 1, -1, 0, 0, 0, -1, 0), Point3(0, 0, 0));
static const Pose3 bTcX(Rot3::Ypr(0.1, -0.3, 0.05), Point3(0.25, 0.1, 0.4));

// One corner: robot pose and tag pose both unknown.
class CornerFactor : public NoiseModelFactorN<Pose3, Pose3> {
  Point3 inTag_;
  Point2 px_;

 public:
  using Base = NoiseModelFactorN<Pose3, Pose3>;
  using Base::evaluateError;
  CornerFactor(Key r, Key t, Point3 p, Point2 z, const SharedNoiseModel& n)
      : Base(n, r, t), inTag_(p), px_(z) {}
  NonlinearFactor::shared_ptr clone() const override { return std::make_shared<CornerFactor>(*this); }
  Vector evaluateError(const Pose3& r, const Pose3& t, OptionalMatrixType Hr,
                       OptionalMatrixType Ht) const override {
    Matrix66 HcR;
    Matrix36 HpT;
    Matrix26 Hc;
    Matrix23 Hp;
    Pose3 cam = r.compose(bTcX * opt, HcR);
    Point3 p = t.transformFrom(inTag_, HpT);
    PinholeCamera<Cal3DS2> c(cam, K);
    try {
      Point2 e = c.project(p, Hc, Hp) - px_;
      if (Hr) *Hr = Hc * HcR;
      if (Ht) *Ht = Hp * HpT;
      return e;
    } catch (const CheiralityException&) {
      if (Hr) *Hr = Matrix26::Zero();
      if (Ht) *Ht = Matrix26::Zero();
      return Vector2::Constant(1e3);
    }
  }
};
static std::vector<Point3> corners(double s) {
  double h = s / 2;
  return {{0, -h, h}, {0, h, h}, {0, h, -h}, {0, -h, -h}};
}
struct Obs { int pose, tag, corner; Point2 px; };

int main() {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::printf("Eigen macros: major %d minor %d\n", EIGEN_MAJOR_VERSION, EIGEN_MINOR_VERSION);
  std::mt19937 rng(190);
  std::normal_distribution<double> g;
  // Tags on a wall at x=6 facing the robot (-x), and two on angled faces.
  std::vector<Pose3> layout, truth;
  for (int i = 0; i < 6; ++i)
    layout.emplace_back(Rot3::Yaw(M_PI + (i % 2 ? 0.5 : -0.3)), Point3(6 + 0.3 * (i % 3), -2.5 + i, 0.8 + 0.3 * (i % 2)));
  truth = layout;
  truth[3] = Pose3(truth[3].rotation(), truth[3].translation() + Point3(0.03, 0.04, 0));  // 5 cm off
  auto pc = corners(0.1651);
  const int N = 60;
  std::vector<Pose2> robot;
  for (int k = 0; k < N; ++k) {
    double u = double(k) / N;
    robot.emplace_back(1.0 + 2.5 * u, 1.8 * std::sin(6 * u), 0.35 * std::sin(9 * u));
  }
  std::vector<Obs> obs;
  for (int k = 0; k < N; ++k)
    for (int t = 0; t < 6; ++t) {
      std::vector<Obs> four;
      for (int c = 0; c < 4; ++c) try {
          PinholeCamera<Cal3DS2> cam(Pose3(robot[k]) * bTcX * opt, K);
          Point2 z = cam.project(truth[t].transformFrom(pc[c]));
          if (z.x() > 0 && z.y() > 0 && z.x() < 1600 && z.y() < 1200)
            four.push_back({k, t, c, z + Point2(0.3 * g(rng), 0.3 * g(rng))});
        } catch (const CheiralityException&) {}
      if (four.size() == 4) obs.insert(obs.end(), four.begin(), four.end());
    }
  std::printf("%zu corners over %d poses\n", obs.size(), N);

  auto px = noiseModel::Isotropic::Sigma(2, 0.3);
  auto pxR = noiseModel::Robust::Create(noiseModel::mEstimator::Huber::Create(1.345), px);
  Vector6 tagS; tagS << .02, .02, .02, .05, .05, .05;
  Vector6 floorS; floorS << 1e-3, 1e-3, 10, 10, 10, 1e-3;

  std::printf("Derivatives\n");
  {
    CornerFactor f(X(0), T(0), pc[1], Point2(700, 500), px);
    Values v; v.insert(X(0), Pose3(robot[5])); v.insert(T(0), layout[2]);
    auto lin = std::dynamic_pointer_cast<JacobianFactor>(f.linearize(v));
    double worst = 0;
    for (Key key : {X(0), T(0)}) for (int i = 0; i < 6; ++i) {
        Vector6 d = Vector6::Zero(); d(i) = 1e-5;
        Values a = v, b = v;
        a.update(key, v.at<Pose3>(key).retract(d)); b.update(key, v.at<Pose3>(key).retract(-d));
        Vector num = f.whitenedError(a) - f.whitenedError(b); num /= 2e-5;
        worst = std::max(worst, (num - lin->getA(lin->find(key)).col(i)).norm() / (1 + num.norm()));
      }
    std::printf("  worst relative difference %.1e\n", worst);
    check(worst < 1e-5, "analytic derivatives match numerical ones");
  }

  std::printf("Field map (tag 3 is really 5.0 cm off)\n");
  auto build = [&](bool robust, bool outliers) {
    NonlinearFactorGraph gr;
    std::mt19937 r2(7);
    for (int t = 0; t < 6; ++t) gr.addPrior(T(t), layout[t], noiseModel::Diagonal::Sigmas(tagS));
    for (int k = 0; k < N; ++k) gr.addPrior(X(k), Pose3(robot[k].compose(Pose2(0, 0, 0))), noiseModel::Diagonal::Sigmas(floorS));
    for (auto& o : obs) {
      Point2 z = o.px;
      if (outliers && r2() % 20 == 0) z += Point2(120, -90);
      gr.emplace_shared<CornerFactor>(X(o.pose), T(o.tag), pc[o.corner], z, robust ? SharedNoiseModel(pxR) : SharedNoiseModel(px));
    }
    return gr;
  };
  Values init;
  for (int t = 0; t < 6; ++t) init.insert(T(t), layout[t]);
  for (int k = 0; k < N; ++k) init.insert(X(k), Pose3(robot[k] * Pose2(0.1 * g(rng), 0.1 * g(rng), 0.05 * g(rng))));
  // Relative position, since only priors pin the whole map.
  auto rel = [&](const Values& v) {
    Point3 got = v.at<Pose3>(T(2)).transformTo(v.at<Pose3>(T(3)).translation());
    return (got - truth[2].transformTo(truth[3].translation())).norm();
  };
  {
    auto gr = build(true, false);
    auto t0 = Clock::now();
    LevenbergMarquardtOptimizer opt2(gr, init);
    Values r = opt2.optimize();
    double dt = ms(t0);
    Marginals m(gr, r);
    double sd = std::sqrt(m.marginalCovariance(T(3)).block<3, 3>(3, 3).trace());
    std::printf("  before %.1f mm, after %.1f mm (tag 3 relative to tag 2), claimed absolute sd %.1f mm, %zu iterations, %.1f ms\n",
                1e3 * rel(init), 1e3 * rel(r), 1e3 * sd, opt2.iterations(), dt);
    check(rel(r) < 0.01, "moved tag found to within 1 cm");
  }
  {
    auto gr = build(false, true);
    LevenbergMarquardtOptimizer plain(gr, init);
    double bad = rel(plain.optimize());
    GncParams<LevenbergMarquardtParams> p;
    p.setVerbosityGNC(GncParams<LevenbergMarquardtParams>::Verbosity::SILENT);
    std::vector<size_t> known;
    for (size_t i = 0; i < size_t(6 + N); ++i) known.push_back(i);
    p.setKnownInliers(known);
    auto t0 = Clock::now();
    GncOptimizer<GncParams<LevenbergMarquardtParams>> gnc(gr, init, p);
    double good = rel(gnc.optimize());
    std::printf("  5%% wrong corners: plain %.1f mm, GNC %.1f mm, %.0f ms\n", 1e3 * bad, 1e3 * good, ms(t0));
    check(good < 0.01, "GNC survives 5% wrong corners");
  }

  std::printf("Floor smoother with GTSAM's PlanarProjectionFactor1, 20-pose window\n");
  auto odo = noiseModel::Diagonal::Sigmas(Vector3(0.01, 0.01, 0.005));
  auto run = [&](auto& sm, const char* name) {
    std::mt19937 r3(3);
    std::vector<double> times;
    double worst = 0;
    Pose2 last = robot[0] * Pose2(0.05, -0.05, 0.02);
    for (int k = 0; k < N; ++k) {
      NonlinearFactorGraph gr; Values v; FixedLagSmoother::KeyTimestampMap ts;
      if (k == 0) gr.addPrior(X(0), last, noiseModel::Diagonal::Sigmas(Vector3(.2, .2, .1)));
      else {
        Pose2 step = robot[k - 1].between(robot[k]) * Pose2(0.01 * g(r3), 0.01 * g(r3), 0.005 * g(r3));
        gr.emplace_shared<BetweenFactor<Pose2>>(X(k - 1), X(k), step, odo);
        last = last * step;
      }
      v.insert(X(k), last); ts[X(k)] = 0.02 * k;
      for (auto& o : obs) if (o.pose == k)
          gr.emplace_shared<PlanarProjectionFactor1>(X(k), truth[o.tag].transformFrom(pc[o.corner]), o.px, bTcX * opt, K, pxR);
      auto t0 = Clock::now();
      sm.update(gr, v, ts);
      last = sm.template calculateEstimate<Pose2>(X(k));
      times.push_back(ms(t0));
      if (k > 2) worst = std::max(worst, (last.translation() - robot[k].translation()).norm());
    }
    std::sort(times.begin(), times.end());
    std::printf("  %-12s worst error %.1f mm, median %.2f ms, slowest %.2f ms\n", name, 1e3 * worst, times[N / 2], times.back());
    check(worst < 0.05, name);
  };
  BatchFixedLagSmoother b(0.4); run(b, "batch");
  IncrementalFixedLagSmoother i(0.4); run(i, "incremental");
  std::printf("%d failures\n", failures);
  return failures;
}
