#pragma once

// Terminal-aware help formatting shared by the BFA tools.
//
// The help text is stored unwrapped and laid out at print time so the
// manual follows the width of the terminal that runs --help instead of
// being hard-wrapped at a fixed column.

#include <cstdlib>
#include <ostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace bfa_tools
{
    struct HelpEntry
    {
        const char* flags;
        const char* text;
    };

    // Usable width for the manual: the terminal width when stdout is a
    // terminal, then $COLUMNS, then 80. Clamped so narrow windows stay
    // readable and very wide ones do not stretch the text into one line.
    inline unsigned helpWidth()
    {
        unsigned width = 0;

#ifdef _WIN32
        CONSOLE_SCREEN_BUFFER_INFO info;

        if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info))
            width = static_cast<unsigned>(info.srWindow.Right -
                info.srWindow.Left + 1);
#else
        winsize size;

        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0)
            width = size.ws_col;
#endif

        if (width == 0)
        {
            const char* columns = std::getenv("COLUMNS");

            if (columns != nullptr)
            {
                const int parsed = std::atoi(columns);

                if (parsed > 0)
                    width = static_cast<unsigned>(parsed);
            }
        }

        if (width == 0)
            width = 80;

        if (width < 56)
            width = 56;

        if (width > 120)
            width = 120;

        return width;
    }

    inline std::vector<std::string> splitWords(const std::string& text)
    {
        std::vector<std::string> words;
        std::string current;

        for (size_t i = 0; i < text.size(); ++i)
        {
            const char c = text[i];

            if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            {
                if (!current.empty())
                {
                    words.push_back(current);
                    current.clear();
                }

                continue;
            }

            current.push_back(c);
        }

        if (!current.empty())
            words.push_back(current);

        return words;
    }

    // Greedy word wrap. |indent| prefixes every produced line.
    inline void printWrapped(
        std::ostream& out,
        const std::string& text,
        unsigned width,
        const std::string& indent)
    {
        const std::vector<std::string> words = splitWords(text);

        if (words.empty())
        {
            out << "\n";
            return;
        }

        std::string line = indent;

        for (size_t i = 0; i < words.size(); ++i)
        {
            const std::string& word = words[i];
            const bool first = line.size() == indent.size();
            const size_t addition = first ? word.size() : word.size() + 1;

            if (!first && line.size() + addition > width)
            {
                out << line << "\n";
                line = indent;
            }

            if (line.size() > indent.size())
                line += ' ';

            line += word;
        }

        if (line.size() > indent.size())
            out << line << "\n";
    }

    // One option row: the flag column is sized from the widest flag, and
    // the description wraps under itself. Oversized flag columns fall
    // back to an indented description on the next line.
    inline void printHelpEntries(
        std::ostream& out,
        const HelpEntry* entries,
        size_t count,
        unsigned width)
    {
        size_t widest = 0;

        for (size_t i = 0; i < count; ++i)
        {
            const size_t length = std::string(entries[i].flags).size();

            if (length > widest)
                widest = length;
        }

        const size_t column = widest + 4;

        for (size_t i = 0; i < count; ++i)
        {
            const std::string flags(entries[i].flags);
            const std::string text(entries[i].text);

            if (column > width / 2)
            {
                out << "  " << flags << "\n";
                printWrapped(out, text, width, "      ");
                continue;
            }

            std::string line = "  " + flags;

            while (line.size() < column)
                line += ' ';

            const std::vector<std::string> words = splitWords(text);

            if (words.empty())
            {
                out << line << "\n";
                continue;
            }

            std::string row = line;
            bool empty = true;

            for (size_t w = 0; w < words.size(); ++w)
            {
                const std::string& word = words[w];
                const size_t addition = empty ? word.size() : word.size() + 1;

                if (!empty && row.size() + addition > width)
                {
                    out << row << "\n";
                    row.assign(column, ' ');
                    empty = true;
                }

                if (!empty)
                    row += ' ';

                row += word;
                empty = false;
            }

            if (!empty)
                out << row << "\n";
        }
    }

    inline void printHelpEntries(
        std::ostream& out,
        const std::vector<HelpEntry>& entries,
        unsigned width)
    {
        printHelpEntries(out, entries.data(), entries.size(), width);
    }
}
