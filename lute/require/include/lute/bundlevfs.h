#pragma once

#include "lute/modulepath.h"

#include "Luau/DenseHash.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

class BundleVfs
{
public:
    BundleVfs(Luau::DenseHashMap<std::string, std::string> luauConfigFiles, Luau::DenseHashMap<std::string, std::string> bundleMap);

    NavigationStatus resetToPath(const std::string& path);

    NavigationStatus toParent();
    NavigationStatus toChild(const std::string& name);

    bool isModulePresent() const;
    std::string getIdentifier() const;
    std::optional<std::string> getContents(const std::string& path) const;

    ConfigStatus getConfigStatus() const;
    std::optional<std::string> getConfig() const;

private:
    // All contexts see the same immutable files, but navigate independently.
    struct Files
    {
        Luau::DenseHashMap<std::string, std::string> filePathToBytecode;
        Luau::DenseHashMap<std::string, std::string> luauConfigFiles;
    };
    std::shared_ptr<const Files> files;
    std::optional<ModulePath> modulePath;
};
