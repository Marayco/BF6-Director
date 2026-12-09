#include "core/last_words.h"

#include <cstdio>

namespace bf6d {

std::string StackFrameLine(int index, uintptr_t address, const std::string& module_path, uintptr_t module_base) {
  char line[400];
  if (module_path.empty() || address < module_base) {
    std::snprintf(line, sizeof(line), "  #%d 0x%llX", index, static_cast<unsigned long long>(address));
    return line;
  }
  const size_t slash = module_path.find_last_of("\\/");
  const std::string name = slash == std::string::npos ? module_path : module_path.substr(slash + 1);
  std::snprintf(line, sizeof(line), "  #%d %s+0x%llX", index, name.c_str(),
                static_cast<unsigned long long>(address - module_base));
  return line;
}

}  // namespace bf6d
