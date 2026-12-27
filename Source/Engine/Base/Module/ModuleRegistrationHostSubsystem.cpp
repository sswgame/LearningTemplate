#include "pch.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"

#include "Core/Base/Constants.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Module/ModuleBuildID.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        constexpr uint8  kScopeCount       = static_cast<uint8>( ModuleSubsystemScope::Count ); ///< 범위 열거자 수
        constexpr uint32 kBuildIDHexDigits = sizeof( uint64 ) * 2;                              ///< 빌드 id 글의 16진 자리 수
    } // namespace

    // 엔진이 공용 범위에 손으로 세운다(`Engine::initialize`). 칸만 등록해 게임 · 에디터 모듈 범위에도 건다.
    SW_ENGINE_SUBSYSTEM_SLOT( ModuleRegistrationHostSubsystem );

    ModuleRegistrationHostSubsystem::ModuleRegistrationHostSubsystem( SubsystemCollection& processScope, SubsystemCollection& engineScope, SubsystemHostMask hostMask )
        : _pProcessScope{ &processScope }
        , _pEngineScope{ &engineScope }
        , _hostMask{ hostMask }
        , _arrPhaseSubscriber{}
        , _mapHead{}
        , _mapAttachedObject{}
        , _mapImageKey{}
        , _mountedLocator{ *this, ModuleLocatorType::GameModules }
        , _hostModuleLocator{ *this, ModuleLocatorType::HostModules }
    {
    }

    ModuleRegistrationHostSubsystem::HeadRecord ModuleRegistrationHostSubsystem::mergeHeads( string_view moduleName, HeadRecord received )
    {
        HeadRecord& cached = _mapHead[string{ moduleName }]; // 없으면 빈 칸을 만든다 — 찾고 넣는 조회 둘을 하나로
        if ( received._pTypeHead != nullptr )
            cached._pTypeHead = received._pTypeHead;
        if ( received._pEnumHead != nullptr )
            cached._pEnumHead = received._pEnumHead;
        return cached;
    }

    optional<uint64> ModuleRegistrationHostSubsystem::findThisBuildID()
    {
        ModuleRegistrationHostSubsystem* const pHost = engine::findSubsystem<ModuleRegistrationHostSubsystem>();
        return ModuleBuildID::foldImageKeys( pHost != nullptr ? pHost->collectImageKeys() : vector<string>{} );
    }

    vector<string> ModuleRegistrationHostSubsystem::collectImageKeys()
    {
        unordered_map<const void*, string> mapImageKey;
        vector<string>                     listImageKey;
        const auto                         addImage = [this, &mapImageKey, &listImageKey]( const void* pAddress )
        {
            const auto   cachedIt = _mapImageKey.find( pAddress );
            const string imageKey = cachedIt != _mapImageKey.end() ? cachedIt->second : ModuleBuildID::find( pAddress )._id;
            mapImageKey[pAddress] = imageKey;
            listImageKey.push_back( imageKey );
        };
        // 등록자는 그 모듈 이미지의 정적 저장소에 있다. 타입 · 열거형이 없는 모듈은 붙인 등록 줄로 센다(겹친 이미지는 접을 때 한 번만 센다).
        for ( const auto& entry : _mapHead )
        {
            if ( entry.second._pTypeHead != nullptr )
                addImage( entry.second._pTypeHead );
            if ( entry.second._pEnumHead != nullptr )
                addImage( entry.second._pEnumHead );
        }
        for ( const auto& entry : _mapAttachedObject )
        {
            if ( entry.second.empty() == false )
                addImage( entry.second.front() );
        }
        _mapImageKey = std::move( mapImageKey );
        return listImageKey;
    }

    string ModuleRegistrationHostSubsystem::findThisBuildIDText()
    {
        const optional<uint64> buildID = findThisBuildID();
        if ( buildID.has_value() == false )
            return string{};
        StringBuilder<constant::buffer::kMax32> text;
        text.appendFormat( "%#", Fmt( *buildID, Format().hex().width( kBuildIDHexDigits ).zeroPad() ) );
        return string{ text.c_str() };
    }

    Subscription ModuleRegistrationHostSubsystem::subscribeModulePhase( ModulePhase phase, const ModulePhaseDelegate& delegate )
    {
        return _arrPhaseSubscriber[static_cast<uint32>( phase )].add( delegate );
    }

    void ModuleRegistrationHostSubsystem::publishModulePhase( const ModulePhasePublishKey& /*key*/, ModulePhase phase, string_view moduleName )
    {
        if ( phase == ModulePhase::ImagesChanged )
            (void)collectImageKeys(); // 빌드 id 를 적는 쪽이 없는 호스트도 내린 이미지의 주소를 캐시에 남기지 않는다
        _arrPhaseSubscriber[static_cast<uint32>( phase )].broadcast( moduleName );
    }

    SubsystemCollection& ModuleRegistrationHostSubsystem::resolveScope( ModuleSubsystemScope scope ) const
    {
        return scope == ModuleSubsystemScope::Process ? *_pProcessScope : *_pEngineScope;
    }

    bool ModuleRegistrationHostSubsystem::mountModule( string_view moduleName, const ModuleSubsystemAutoRegister* pHead )
    {
        // 사슬은 나중에 만든 것이 앞이다 — 만든 순서(정적 초기화 순서)로 더한다. 초기화 순서는 그와 상관없이 의존이 정한다.
        vector<const ModuleSubsystemAutoRegister*> listAutoRegister;
        for ( const ModuleSubsystemAutoRegister* pAutoRegister = pHead; pAutoRegister != nullptr; pAutoRegister = pAutoRegister->getNext() )
        {
            listAutoRegister.push_back( pAutoRegister );
        }
        bool bMounted = true;
        for ( uint8 scopeIndex = 0; scopeIndex < kScopeCount; ++scopeIndex )
        {
            const ModuleSubsystemScope scope            = static_cast<ModuleSubsystemScope>( scopeIndex );
            SubsystemCollection&       target           = resolveScope( scope );
            bool                       bHasAutoRegister = false;
            for ( const ModuleSubsystemAutoRegister* pAutoRegister : listAutoRegister )
            {
                bHasAutoRegister = bHasAutoRegister || pAutoRegister->getTargetScope() == scope;
            }
            if ( bHasAutoRegister == false )
                continue;
            // 같은 모듈을 내리지 않고 다시 올리면 앞 이미지의 서브시스템이 남는다 — 올리는 쪽의 잘못이라 덮지 않고 알린다.
            if ( target.findChildScope( moduleName ) != nullptr )
            {
                SW_LOG_ERROR_ID( "ModuleRegistrationHostSubsystem.ModuleMountedSubsystemsAgain", "Module '%#' mounted its subsystems again without unloading - the earlier image's subsystems stay", moduleName );
                bMounted = false;
                continue;
            }
            SubsystemCollection& moduleScope = target.mountChildScope( moduleName );
            for ( size_t index = listAutoRegister.size(); index > 0; --index )
            {
                if ( listAutoRegister[index - 1]->getTargetScope() == scope )
                    listAutoRegister[index - 1]->addTo( moduleScope );
            }
            if ( moduleScope.initializeAll( _hostMask ) == false )
            {
                SW_LOG_ERROR_ID( "ModuleRegistrationHostSubsystem.ModuleSubsystemsFailed", "Module '%#' subsystems failed: %#", moduleName, moduleScope.getError().c_str() );
                target.unmountChildScope( moduleName );
                bMounted = false;
            }
        }
        return bMounted;
    }

    void ModuleRegistrationHostSubsystem::unmountModule( string_view moduleName )
    {
        // 엔진 범위 쪽이 프로세스 범위 쪽을 찾을 수 있다 — 매단 반대 순서로 뗀다.
        _pEngineScope->unmountChildScope( moduleName );
        _pProcessScope->unmountChildScope( moduleName );
    }

    void* ModuleRegistrationHostSubsystem::findForModule( uint64 typeHash, ModuleLocatorType type ) const
    {
        void* pFound = _pProcessScope->findInMounted( typeHash );
        if ( pFound == nullptr )
            pFound = _pEngineScope->findInMounted( typeHash );
        if ( pFound != nullptr || type == ModuleLocatorType::GameModules )
            return pFound; // 게임 모듈은 호스트 모듈에 보이는 서브시스템을 찾지 못한다 — 호스트 전용의 경계
        // 엔진 범위(기동 단계) → 서비스 → 코어 → 호스트 범위. 선언한 서브시스템이 어느 범위에 섰든 찾는다.
        for ( const ISubsystemLocator* pScope = _pEngineScope; pScope != nullptr; pScope = pScope->getParentScope() )
        {
            pFound = pScope->findHostModuleVisibleInScope( typeHash );
            if ( pFound != nullptr )
                return pFound;
        }
        return nullptr;
    }
} // namespace sw
