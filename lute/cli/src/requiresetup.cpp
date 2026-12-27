#include "lute/requiresetup.h"

#include "lute/bundlevfs.h"
#include "lute/clivfs.h"
#include "lute/packagerequirevfs.h"
#include "lute/packagevfs.h"
#include "lute/require.h"
#include "lute/requirevfs.h"
#include "lute/runtime.h"

#include "Luau/CodeGen.h"
#include "Luau/Require.h"

#include "lualib.h"

#include <memory>
#include <string>
#include <utility>

static void* createRunRequireContext(lua_State* L)
{
    void* ctx = lua_newuserdatadtor(
        L,
        sizeof(RequireCtx),
        [](lua_State*, void* ptr)
        {
            std::destroy_at(static_cast<RequireCtx*>(ptr));
        }
    );

    if (!ctx)
        luaL_error(L, "unable to allocate RequireCtx");

    ctx = new (ctx) RequireCtx{std::make_unique<RequireVfs>(getRuntime(L)->mounts)};

    // Store RequireCtx in the registry to keep it alive for the lifetime of
    // this lua_State. Memory address is used as a key to avoid collisions.
    lua_pushlightuserdata(L, ctx);
    lua_insert(L, -2);
    lua_settable(L, LUA_REGISTRYINDEX);

    return ctx;
}

static void* createCliCommandRequireContext(lua_State* L)
{
    void* ctx = lua_newuserdatadtor(
        L,
        sizeof(RequireCtx),
        [](lua_State*, void* ptr)
        {
            std::destroy_at(static_cast<RequireCtx*>(ptr));
        }
    );

    if (!ctx)
        luaL_error(L, "unable to allocate RequireCtx");

    ctx = new (ctx) RequireCtx{std::make_unique<RequireVfs>(getRuntime(L)->mounts, CliVfs{})};

    // Store RequireCtx in the registry to keep it alive for the lifetime of
    // this lua_State. Memory address is used as a key to avoid collisions.
    lua_pushlightuserdata(L, ctx);
    lua_insert(L, -2);
    lua_settable(L, LUA_REGISTRYINDEX);

    return ctx;
}

static void* createPkgRunRequireContext(
    lua_State* L,
    std::vector<Package::Identifier> directDependencies,
    std::vector<std::pair<Package::Identifier, Package::Info>> allDependencies
)
{
    void* ctx = lua_newuserdatadtor(
        L,
        sizeof(RequireCtx),
        [](lua_State*, void* ptr)
        {
            std::destroy_at(static_cast<RequireCtx*>(ptr));
        }
    );

    if (!ctx)
        luaL_error(L, "unable to allocate RequireCtx");

    Package::UserlandVfs userlandVfs = Package::UserlandVfs::create(std::move(directDependencies), std::move(allDependencies));
    ctx = new (ctx) RequireCtx{std::make_unique<Package::RequireVfs>(std::move(userlandVfs))};

    // Store RequireCtx in the registry to keep it alive for the lifetime of
    // this lua_State. Memory address is used as a key to avoid collisions.
    lua_pushlightuserdata(L, ctx);
    lua_insert(L, -2);
    lua_settable(L, LUA_REGISTRYINDEX);

    return ctx;
}

static void* createBundleRequireContext(lua_State* L, const BundleVfs& bundle)
{
    void* ctx = lua_newuserdatadtor(
        L,
        sizeof(RequireCtx),
        [](lua_State*, void* ptr)
        {
            std::destroy_at(static_cast<RequireCtx*>(ptr));
        }
    );

    if (!ctx)
        luaL_error(L, "unable to allocate RequireCtx");
    ctx = new (ctx) RequireCtx{std::make_unique<RequireVfs>(getRuntime(L)->mounts, bundle)};

    // Store RequireCtx in the registry to keep it alive for the lifetime of
    // this lua_State. Memory address is used as a key to avoid collisions.
    lua_pushlightuserdata(L, ctx);
    lua_insert(L, -2);
    lua_settable(L, LUA_REGISTRYINDEX);

    return ctx;
}

static void configureCliState(lua_State* L)
{
#ifdef LUTE_COMPACT_HEAP
    // Collect more often in the CLI. Leave independent child VMs and other
    // Luau hosts at their defaults. Weak references may expire sooner.
    lua_gc(L, LUA_GCSETGOAL, 150);
    lua_gc(L, LUA_GCSETSTEPMUL, 250);
#endif

    if (Luau::CodeGen::isSupported())
        Luau::CodeGen::create(L);
}

lua_State* setupRunState(Runtime& runtime, std::function<void(lua_State*)> preSandboxInit)
{
    runtime.requireContextFactory = createRunRequireContext;

    return setupState(
        runtime,
        [preSandboxInit = std::move(preSandboxInit)](lua_State* L)
        {
            configureCliState(L);

            luaopen_require(L, requireConfigInit, createRunRequireContext(L));
            if (preSandboxInit)
                preSandboxInit(L);
        }
    );
}

lua_State* setupCliCommandState(Runtime& runtime, std::function<void(lua_State*)> preSandboxInit)
{
    runtime.requireContextFactory = createCliCommandRequireContext;

    return setupState(
        runtime,
        [preSandboxInit = std::move(preSandboxInit)](lua_State* L)
        {
            configureCliState(L);

            luaopen_require(L, requireConfigInit, createCliCommandRequireContext(L));
            if (preSandboxInit)
                preSandboxInit(L);
        }
    );
}

struct PkgData
{
    std::vector<Package::Identifier> directDependencies;
    std::vector<std::pair<Package::Identifier, Package::Info>> allDependencies;
};

lua_State* setupPkgRunState(
    Runtime& runtime,
    std::vector<Package::Identifier> directDependencies,
    std::vector<std::pair<Package::Identifier, Package::Info>> allDependencies
)
{
    std::shared_ptr<PkgData> pkgData = std::make_shared<PkgData>(PkgData{std::move(directDependencies), std::move(allDependencies)});
    runtime.requireContextFactory = [pkgData = std::move(pkgData)](lua_State* L) -> void*
    {
        return createPkgRunRequireContext(L, pkgData->directDependencies, pkgData->allDependencies);
    };

    return setupState(
        runtime,
        [&factory = runtime.requireContextFactory](lua_State* L)
        {
            configureCliState(L);

            luaopen_require(L, requireConfigInit, factory(L));
        }
    );
}

lua_State* setupBundleState(
    Runtime& runtime,
    Luau::DenseHashMap<std::string, std::string> luauConfigFiles,
    Luau::DenseHashMap<std::string, std::string> bundleMap
)
{
    runtime.requireContextFactory = [bundle = BundleVfs{std::move(luauConfigFiles), std::move(bundleMap)}](lua_State* L) -> void*
    {
        return createBundleRequireContext(L, bundle);
    };

    return setupState(
        runtime,
        [&factory = runtime.requireContextFactory](lua_State* L)
        {
            configureCliState(L);

            luaopen_require(L, requireConfigInit, factory(L));
        }
    );
}
