#include "pch.h"

#include "ModuleManager/ModuleLibrary.h"

#include "Core/File/FileUtil.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Module/ModuleLibraryUtil.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Module/EngineABIDigest.h"

namespace sw
{
    ModuleLibrary::ModuleLibrary() noexcept
        : _name{}
        , _library{}
        , _pendingHeads{}
        , _bTypesRegistered{ SW_FALSE }
        , _bKeepLoaded{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ModuleLibrary::~ModuleLibrary()
    {
        unload();
    }

    ModuleLibrary::ModuleLibrary( ModuleLibrary&& other ) noexcept
        : _name{ std::move( other._name ) }
        , _library{ std::move( other._library ) }
        , _pendingHeads{ other._pendingHeads }
        , _bTypesRegistered{ other._bTypesRegistered }
        , _bKeepLoaded{ other._bKeepLoaded }
        , _reserved{ 0 }
    {
        other._pendingHeads     = engine::ModuleRegistrarHeads{};
        other._bTypesRegistered = SW_FALSE;
        other._bKeepLoaded      = SW_FALSE;
    }

    ModuleLibrary& ModuleLibrary::operator=( ModuleLibrary&& other ) noexcept
    {
        if ( this != &other )
        {
            unload();
            _name                   = std::move( other._name );
            _library                = std::move( other._library );
            _pendingHeads           = other._pendingHeads;
            _bTypesRegistered       = other._bTypesRegistered;
            _bKeepLoaded            = other._bKeepLoaded;
            other._pendingHeads     = engine::ModuleRegistrarHeads{};
            other._bTypesRegistered = SW_FALSE;
            other._bKeepLoaded      = SW_FALSE;
        }
        return *this;
    }

    ModuleLibrary ModuleLibrary::load( string_view moduleName )
    {
        const AbsolutePath libraryPath = ModuleLibraryUtil::findModuleLibraryPath( moduleName );
        if ( libraryPath.empty() || FileUtil::exists( libraryPath ) == false )
            return ModuleLibrary{};
        ModuleLibrary module = open( moduleName, libraryPath );
        module.registerTypes();
        return module;
    }

    ModuleLibrary ModuleLibrary::open( string_view moduleName, const AbsolutePath& libraryPath )
    {
        ModuleLibrary module;
        if ( libraryPath.empty() )
            return module;
        module._library = DynamicLibrary::loadAt( libraryPath ); // 실패하면 OS 오류를 경고로 남긴다
        if ( module._library.isValid() == false )
            return module;
        module._name = string{ moduleName };
        // 로드하는 순간 이 라이브러리의 정적 등록자가 전역 머리에 매달린다. 떼어 두어야 다음 라이브러리가 제 것만 단다(실패해도 남기지 않는다).
        module._pendingHeads = engine::peekGlobalRegistrarHeads();
        engine::setGlobalRegistrarHeads( engine::ModuleRegistrarHeads{} );
        const bool bUsable = engine::isModuleBuiltWithThisEngine( module._library.getView(), moduleName ) && engine::verifyModuleRegistrars( moduleName, module._pendingHeads );
        if ( bUsable == false )
            return ModuleLibrary{}; // 대조가 이유를 남겼다. 등록하지 않은 라이브러리는 소멸이 내린다
        return module;
    }

    void ModuleLibrary::registerTypes()
    {
        if ( _library.isValid() == false || _bTypesRegistered == SW_TRUE )
            return;
        engine::registerModuleTypes( _name, _pendingHeads );
        _pendingHeads     = engine::ModuleRegistrarHeads{};
        _bTypesRegistered = SW_TRUE;
    }

    void ModuleLibrary::unregisterTypes()
    {
        if ( _bTypesRegistered == SW_FALSE )
            return;
        _bTypesRegistered = SW_FALSE;
        engine::unregisterModuleTypes( _name );
    }

    void ModuleLibrary::unload()
    {
        _pendingHeads = engine::ModuleRegistrarHeads{};
        if ( _library.isValid() == false )
            return;
        const bool bRegistrationOrphaned = _bTypesRegistered == SW_TRUE && engine::areEngineSubsystemsBound() == false;
        if ( bRegistrationOrphaned )
            _bTypesRegistered = SW_FALSE; // 걷을 곳이 없다 — 아래에서 라이브러리를 프로세스 끝까지 둔다
        else
            unregisterTypes();
        if ( bRegistrationOrphaned || _bKeepLoaded == SW_TRUE )
            (void)_library.leakForProcessLifetime();
        else
            _library.reset();
        _bKeepLoaded = SW_FALSE;
    }

    DynamicLibrary ModuleLibrary::releaseLibrary()
    {
        SW_ASSERT( _bTypesRegistered == SW_FALSE );
        _pendingHeads = engine::ModuleRegistrarHeads{};
        _bKeepLoaded  = SW_FALSE;
        return std::move( _library );
    }
} // namespace sw
