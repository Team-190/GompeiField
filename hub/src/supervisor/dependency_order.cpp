#include "gompeifield/supervisor/dependency_order.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace gompeifield::supervisor {

std::string DependencyOrder::describe() const {
  std::ostringstream out;
  for (const auto& id : duplicateIds) {
    out << "tool id \"" << id << "\" is installed more than once\n";
  }
  for (const auto& [tool, dependency] : missing) {
    out << "\"" << tool << "\" depends on \"" << dependency << "\", which isn't installed\n";
  }
  if (!cycle.empty()) {
    out << "dependency cycle: ";
    for (std::size_t i = 0; i < cycle.size(); ++i) {
      out << (i == 0 ? "" : " -> ") << cycle[i];
    }
    out << "\n";
  }
  return out.str();
}

DependencyOrder orderByDependencies(const std::vector<DependencyNode>& nodes) {
  DependencyOrder result;

  std::map<std::string, std::set<std::string>> deps;  // id -> its dependencies
  for (const auto& node : nodes) {
    if (!deps.emplace(node.id, std::set<std::string>(node.dependsOn.begin(), node.dependsOn.end()))
             .second) {
      if (std::find(result.duplicateIds.begin(), result.duplicateIds.end(), node.id) ==
          result.duplicateIds.end()) {
        result.duplicateIds.push_back(node.id);
      }
    }
  }
  for (const auto& [id, dependencies] : deps) {
    for (const auto& dependency : dependencies) {
      if (!deps.contains(dependency)) {
        result.missing.emplace_back(id, dependency);
      }
    }
  }
  if (!result.duplicateIds.empty() || !result.missing.empty()) {
    return result;
  }

  // Kahn's algorithm; std::set keeps ready tools in id order.
  std::map<std::string, std::size_t> remaining;
  std::map<std::string, std::vector<std::string>> dependents;
  for (const auto& [id, dependencies] : deps) {
    remaining[id] = dependencies.size();
    for (const auto& dependency : dependencies) {
      dependents[dependency].push_back(id);
    }
  }
  std::set<std::string> ready;
  for (const auto& [id, count] : remaining) {
    if (count == 0) {
      ready.insert(id);
    }
  }
  while (!ready.empty()) {
    const std::string id = *ready.begin();
    ready.erase(ready.begin());
    result.order.push_back(id);
    for (const auto& dependent : dependents[id]) {
      if (--remaining[dependent] == 0) {
        ready.insert(dependent);
      }
    }
  }
  if (result.order.size() == deps.size()) {
    return result;
  }

  // Something is left: find one cycle among the leftovers to report.
  result.order.clear();
  std::map<std::string, int> mark;  // 0 = new, 1 = on stack, 2 = done
  std::vector<std::string> stack;
  const std::function<bool(const std::string&)> visit = [&](const std::string& id) {
    mark[id] = 1;
    stack.push_back(id);
    for (const auto& dependency : deps.at(id)) {
      if (mark[dependency] == 1) {
        const auto start = std::find(stack.begin(), stack.end(), dependency);
        result.cycle.assign(start, stack.end());
        result.cycle.push_back(dependency);
        return true;
      }
      if (mark[dependency] == 0 && visit(dependency)) {
        return true;
      }
    }
    stack.pop_back();
    mark[id] = 2;
    return false;
  };
  // LCOV_EXCL_BR_LINE: the loop always ends early, at the first one left
  for (const auto& [id, count] : remaining) {
    // LCOV_EXCL_BR_LINE: the first one left always leads to the cycle
    if (count > 0 && mark[id] == 0 && visit(id)) {
      break;
    }
  }
  return result;
}

}  // namespace gompeifield::supervisor
