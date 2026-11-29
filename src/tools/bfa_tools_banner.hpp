#pragma once

// TrinityCore tool banner. The art is identical to
// src/common/Banner.cpp so the standalone tools match the rest of the
// TrinityCore family without linking the server library.
#include <ostream>

namespace bfa_tools
{
    inline void showBanner(std::ostream& out, const char* applicationName,
        const char* subtitle)
    {
        out << applicationName << "\n";
        out << subtitle << "\n";
        out << " ______                       __\n";
        out << "/\\__  _\\       __          __/\\ \\__\n";
        out << "\\/_/\\ \\/ _ __ /\\_\\    ___ /\\_\\ \\, _\\  __  __\n";
        out << "   \\ \\ \\/\\`'__\\/\\ \\ /' _ `\\/\\ \\ \\ \\/ /\\ \\/\\ \\\n";
        out << "    \\ \\ \\ \\ \\/ \\ \\ \\/\\ \\/\\ \\ \\ \\ \\ \\_\\ \\ \\_\\ \\\n";
        out << "     \\ \\_\\ \\_\\  \\ \\_\\ \\_\\ \\_\\ \\_\\ \\__\\\\/`____ \\\n";
        out << "      \\/_/\\/_/   \\/_/\\/_/\\/_/\\/_/\\/__/ `/___/> \\\n";
        out << "                                 C O R E  /\\___/\n";
        out << "http://TrinityCore.org                    \\/__/\n\n";
        out << "\n";
    }
}
