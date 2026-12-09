// Prints every contract value as "Group NAME value", for tools/check.py to compare against
// tools/contracts/contracts.txt.

#include "core/contracts.h"

#include <cstdio>

int main() {
    const auto print = [](const rota::core::NamedConstant& c) {
        std::printf("%s %s %lld\n", c.group, c.name, static_cast<long long>(c.value));
    };
    for (const rota::core::NamedConstant& c : rota::core::GDSCRIPT_CONSTANTS) print(c);
    for (const rota::core::Command::Spec& c : rota::core::Command::COMMANDS) print({ "CommandType", c.name, c.type });
    print({ "CommandType", "CMD_TOGGLE_CLOCK", rota::core::Command::CMD_TOGGLE_CLOCK });
    for (const rota::core::NamedConstant& c : rota::core::DRAW_STREAMS) print(c);
    return 0;
}
