#include "pch.h"

#include "Dev/Tools/Module/ModuleLibrary.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"

#include "Engine/Base/Module/EngineABIUtil.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 동적 모듈 하나의 이름 찍힌 등록자(전역 변수)가 모두 @p moduleName 의 것인지 봅니다.
         * @details 등록자는 정의한 대상의 이름(`SW_GAME_AUTO_REGISTER_MODULE`)으로 오르고 그 이름으로 내린다. 올리는 쪽 이름과 다르면 다른 이미지(먼저 올려야 할 공용 모듈)의
         *          등록자가 섞인 것이다 — 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool verifyModuleAutoRegisterNames( string_view moduleName, const engine::ModuleAutoRegisterHeads& heads )
        {
            bool bMatched = true;
            for ( const GlobalVariableAutoRegister* pAutoRegister = heads._pVariable; pAutoRegister != nullptr; pAutoRegister = pAutoRegister->_pNext )
            {
                if ( moduleName == pAutoRegister->_desc._moduleName )
                    continue;
                SW_LOG_ERROR_ID( "ModuleTypeRegistry.GlobalVariableBelongsModule", "Global variable %# belongs to module '%#' but was loaded with '%#' — load that module first (ModuleHotReloadManager::loadSharedModule)",
                                 pAutoRegister->_desc._name, pAutoRegister->_desc._moduleName, moduleName );
                bMatched = false;
            }
            return bMatched;
        }
    } // namespace

    ModuleLibrary::ModuleLibrary() noexcept
        : _name{}
        , _library{}
        , _heads{}
        , _bTypesRegistered{ SW_FALSE }
        , _bKeepLoaded{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ModuleLibrary::ModuleLibrary( string_view moduleName, DynamicLibrary library, const engine::ModuleAutoRegisterHeads& heads )
        : _name{ moduleName }
        , _library{ std::move( library ) }
        , _heads{ heads }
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
        , _heads{ other._heads }
        , _bTypesRegistered{ other._bTypesRegistered }
        , _bKeepLoaded{ other._bKeepLoaded }
        , _reserved{ 0 }
    {
        other._heads            = engine::ModuleAutoRegisterHeads{};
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
            _heads                  = other._heads;
            _bTypesRegistered       = other._bTypesRegistered;
            _bKeepLoaded            = other._bKeepLoaded;
            other._heads            = engine::ModuleAutoRegisterHeads{};
            other._bTypesRegistered = SW_FALSE;
            other._bKeepLoaded      = SW_FALSE;
        }
        return *this;
    }

    ModuleLibrary ModuleLibrary::load( string_view moduleName )
    {
        const AbsolutePath libraryPath = DynamicLibrary::findModuleLibraryPath( moduleName );
        if ( libraryPath.empty() || FileUtil::exists( libraryPath ) == false )
            return ModuleLibrary{};
        ModuleLibrary module = open( moduleName, libraryPath );
        if ( module.registerTypes() == false )
            return ModuleLibrary{}; // 등록은 걷혔다. 쥔 라이브러리는 소멸이 내린다
        return module;
    }

    ModuleLibrary ModuleLibrary::open( string_view moduleName, const AbsolutePath& libraryPath )
    {
        if ( libraryPath.empty() )
            return ModuleLibrary{};
        const engine::ModuleAutoRegisterHeads previousHeads = engine::ModuleRegistrationUtil::peekGlobalAutoRegisterHeads();
        DynamicLibrary                        library;
        {
            // 이 구간에서 도는 정적 등록자는 사슬에 달려 `registerTypes` 가 붙인다(`ScopedModuleLibraryLoad`).
            const ScopedModuleLibraryLoad imageLoadScope;
            library = DynamicLibrary::loadAt( libraryPath ); // 실패하면 OS 오류를 경고로 남긴다
        }
        if ( library.isValid() == false )
        {
            // 초기화 도중 실패한 이미지가 단 등록자는 이미지와 함께 사라졌다. 머리를 되돌려 다음 라이브러리가 걷지 않게 한다.
            engine::ModuleRegistrationUtil::setGlobalAutoRegisterHeads( previousHeads );
            return ModuleLibrary{};
        }
        // 로드하는 순간 이 라이브러리의 정적 등록자가 전역 머리에 매달린다. 떼어 두어야 다음 라이브러리가 제 것만 단다(실패해도 남기지 않는다).
        const engine::ModuleAutoRegisterHeads heads = engine::ModuleRegistrationUtil::peekGlobalAutoRegisterHeads();
        engine::ModuleRegistrationUtil::setGlobalAutoRegisterHeads( engine::ModuleAutoRegisterHeads{} );
        const bool bUsable = engine::EngineABIUtil::isModuleBuiltWithThisEngine( library.getView(), moduleName ) && verifyModuleAutoRegisterNames( moduleName, heads );
        if ( bUsable == false )
            return ModuleLibrary{}; // 대조가 이유를 남겼다. 등록하지 않은 라이브러리는 소멸이 내린다
        return ModuleLibrary{ moduleName, std::move( library ), heads };
    }

    bool ModuleLibrary::registerTypes()
    {
        if ( _library.isValid() == false )
            return false;
        if ( _bTypesRegistered == SW_TRUE )
            return true;
        // 머리는 비우지 않는다. 걷은 뒤 같은 이미지로 다시 올리면 서브시스템 · 등록 줄 · 전역 변수까지 새로 붙어야 한다(타입 머리 캐시는 타입 · 열거형만 든다).
        if ( engine::ModuleRegistrationUtil::registerModuleTypes( _name, _heads ) == false )
            return false;
        _bTypesRegistered = SW_TRUE;
        return true;
    }

    void ModuleLibrary::unregisterTypes()
    {
        if ( _bTypesRegistered == SW_FALSE )
            return;
        _bTypesRegistered = SW_FALSE;
        engine::ModuleRegistrationUtil::unregisterModuleTypes( _name );
    }

    void ModuleLibrary::unload()
    {
        _heads = engine::ModuleAutoRegisterHeads{};
        if ( _library.isValid() == false )
            return;
        const bool bRegistrationOrphaned = _bTypesRegistered == SW_TRUE && engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false;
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
        _heads       = engine::ModuleAutoRegisterHeads{};
        _bKeepLoaded = SW_FALSE;
        return std::move( _library );
    }
} // namespace sw
