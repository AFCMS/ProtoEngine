#include <string_view>

import protoengine.core;

int main() {
  return std::string_view{protoengine::project_name()} == "ProtoEngine" ? 0 : 1;
}
