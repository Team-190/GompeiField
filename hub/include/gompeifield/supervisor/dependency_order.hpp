#pragma once

// Start order for tools from their manifests' requires.depends_on. Tools with
// no dependency relation start in id order, so the order is deterministic.

#include <string>
#include <utility>
#include <vector>

namespace gompeifield::supervisor {

struct DependencyNode {
  std::string id;
  std::vector<std::string> dependsOn;
};

struct DependencyOrder {
  std::vector<std::string> order;  // start order; stop in reverse

  // Problems. When any is set, `order` is empty.
  std::vector<std::string> duplicateIds;
  std::vector<std::pair<std::string, std::string>> missing;  // (tool, unknown dependency)
  std::vector<std::string> cycle;                            // a, b, ..., a

  [[nodiscard]] bool ok() const { return duplicateIds.empty() && missing.empty() && cycle.empty(); }
  [[nodiscard]] std::string describe() const;
};

DependencyOrder orderByDependencies(const std::vector<DependencyNode>& nodes);

}  // namespace gompeifield::supervisor
