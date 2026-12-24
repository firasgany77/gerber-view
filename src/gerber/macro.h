// Aperture macro definitions (internal to the gerber module).
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "geom.h"

namespace gerber {

struct MacroDef {
    std::string name;
    std::vector<std::string> stmts;
    ShapeP Instantiate(const std::vector<double>& params, double scale,
                       const std::function<void(const std::string&)>& warn) const;
};

std::shared_ptr<MacroDef> ParseMacro(const std::string& block);
bool EvalExpr(const std::string& src, const std::map<int, double>& vars, double& out, std::string& err);

}  // namespace gerber
