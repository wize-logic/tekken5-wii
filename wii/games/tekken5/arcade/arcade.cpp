// SPDX-License-Identifier: MIT
// Tekken 5's other programs (placeholder): the three Tekkens and StarBlade of Arcade History and the main menu's
// "Tekken: Devil Within" are programs of their own, not translated yet (README.md beside this file). The main program
// starts them through the arcade launcher, TK5DATA4.BIN, with LoadExecPS2 (main module 0x2ED63C); the launcher picks
// the game by the third character of its first argument and runs it in place of itself. Here the runner only learns
// which one was asked for (host/title.hpp, other_program).
#include "host/title.hpp"

#include <cctype>
#include <string>
#include <vector>

namespace ps2wii::title {

const char *other_program(const std::string &path, const std::vector<std::string> &args) {
    std::string upper;
    for (const char ch : path) upper += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (upper.find("TK5DATA4.BIN") == std::string::npos) return nullptr;
    // (the launcher's choice: TK5DATA4.BIN at 0x1E00000 reads argv[1][2])
    const char which = args.size() > 1 && args[1].size() > 2 ? args[1][2] : (args.size() == 1 && args[0].size() > 2 ? args[0][2] : 0);
    switch (which) {
    case '1': return "Arcade History: Tekken";
    case '2': return "Arcade History: Tekken 2";
    case '3': return "Arcade History: Tekken 3";
    case 's': return "Arcade History: StarBlade";
    case 'd': return "Tekken: Devil Within";
    default: return "the launcher of Arcade History and Devil Within";
    }
}

}  // namespace ps2wii::title
