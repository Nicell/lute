// Compile only Lute's own embedded source, with the same compiler, flags
// and options as the CLI. Never read or write a runtime cache on disk.
#include "lute/luauflags.h"
#include "lute/options.h"

#include "modules.h"
#include "commands.h"
#include "batteries.h"

#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include <zlib.h>

static void emit(std::ofstream& out, const char* name, const std::pair<std::string_view, std::string_view>* modules, size_t count)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < count; ++i)
    {
        auto [path, source] = modules[i];
        if (path.size() < 5 || path.substr(path.size() - 5) != ".luau" || source == "#directory")
            continue;

        std::string bytes = Luau::compile(std::string(source), copts());
        if (bytes.empty() || bytes.front() == 0)
            continue; // let the normal loader diagnose invalid source
        size_t raw = bytes.size();
        if (raw > 0xffffffffu)
            continue;

        uLongf size = compressBound(uLong(raw));
        std::string compressed(size, 0);
        int status = compress2(
            reinterpret_cast<Bytef*>(compressed.data()), &size, reinterpret_cast<const Bytef*>(bytes.data()), uLong(bytes.size()), Z_BEST_COMPRESSION
        );
        if (status == Z_OK && size < raw)
            bytes = compressed.substr(0, size);
        out << "    {&" << name << "[" << i << "], {\"";
        size_t column = 0;
        for (char byte : bytes)
        {
            const auto c = static_cast<unsigned char>(byte);
            if (++column == 25)
            {
                out << "\"\n     \"";
                column = 1;
            }
            out << "\\x" << hex[c >> 4] << hex[c & 15];
        }
        out << "\", " << bytes.size() << "}, " << raw << "},\n";
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
        return 1;
    setLuauFlags();
    std::ofstream out(argv[1], std::ios::binary);
    emit(out, "lutestdlib", lutestdlib, std::size(lutestdlib));
    emit(out, "lutebatteries", lutebatteries, std::size(lutebatteries));
    emit(out, "luteclicommands", luteclicommands, std::size(luteclicommands));
    out.close();
    return out ? 0 : 1;
}
