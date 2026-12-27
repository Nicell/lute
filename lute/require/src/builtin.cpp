#include "lute/builtin.h"

#include "modules.h"
#include "commands.h"
#include "batteries.h"

#include "Luau/Common.h"
#include "Luau/ExperimentalFlags.h"

#include <cstring>
#include <utility>

#include <zlib.h>

struct Builtin
{
    const std::pair<std::string_view, std::string_view>* module;
    std::string_view code;
    size_t rawSize;
};

static const Builtin builtins[] = {
#include "builtin.inc"
};

std::optional<std::string> getBuiltinBytecode(std::string_view path, std::string_view source, const Luau::CompileOptions& options)
{
    if (path.empty() || path.front() != '@')
        return std::nullopt;

    // Only the CLI defaults match the generated table. Debugger and host
    // compile settings must be honored even for otherwise identical source.
    const auto defaults = copts();
    if (options.optimizationLevel != defaults.optimizationLevel || options.debugLevel != defaults.debugLevel ||
        options.typeInfoLevel != defaults.typeInfoLevel || options.coverageLevel != defaults.coverageLevel ||
        options.vectorPrecision != defaults.vectorPrecision || options.vectorLib || options.vectorCtor || options.vectorType ||
        options.mutableGlobals || options.userdataTypes || options.librariesWithKnownMembers || options.libraryMemberTypeCb ||
        options.libraryMemberConstantCb || options.disabledBuiltins)
        return std::nullopt;

    // Hosts using CLI helpers without the usual setLuauFlags() setup
    // still compile from source when the feature flags differ.
    for (auto* flag = Luau::FValue<bool>::list; flag; flag = flag->next)
        if (!flag->value && strncmp(flag->name, "Luau", 4) == 0 && !Luau::isAnalysisFlagExperimental(flag->name))
            return std::nullopt;

    for (const Builtin& entry : builtins)
    {
        if (entry.module->first != path || entry.module->second != source)
            continue;
        if (entry.rawSize != entry.code.size())
        {
            std::string expanded(entry.rawSize, 0);
            uLongf size = uLongf(entry.rawSize);
            int status = uncompress(
                reinterpret_cast<Bytef*>(expanded.data()), &size, reinterpret_cast<const Bytef*>(entry.code.data()), uLong(entry.code.size())
            );
            if (status != Z_OK || size != entry.rawSize)
                return std::nullopt;
            return expanded;
        }
        return std::string(entry.code);
    }
    return std::nullopt;
}
