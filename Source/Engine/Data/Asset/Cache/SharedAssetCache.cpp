#include "pch.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"

#include "Core/Log/Logger.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"

namespace sw
{
    AssetCacheBase& SharedAssetCacheLookup::getCache( const utf8* pTypeName )
    {
        AssetManager* const   pAssetManager = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        AssetCacheBase* const pCache        = pAssetManager != nullptr ? pAssetManager->getCacheRegistry().findAssetCache( pTypeName ) : nullptr;
        if ( pCache == nullptr )
        {
            SW_LOG_ERROR_ID( "SharedAssetCache.NotRegistered", "Shared asset cache '%#' is not registered - its .cpp needs SW_SHARED_ASSET_CACHE or SW_MODULE_SHARED_ASSET_CACHE, and a module cache lives only while its module is up", pTypeName );
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE ); // 위 오류가 어느 종류인지 남겼다 — Release 에서도 멈춘다
        }
        return *pCache;
    }

    AssetCacheBase* SharedAssetCacheLookup::findCache( const utf8* pTypeName )
    {
        // 엔진 서비스가 서기 전 · 내려간 뒤(정적 객체 · 서비스 없는 테스트가 지은 컴포넌트)에도 부른다 — 그때는 캐시가 없다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return nullptr;
        AssetManager* const pAssetManager = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        return pAssetManager != nullptr ? pAssetManager->getCacheRegistry().findAssetCache( pTypeName ) : nullptr;
    }

    bool SharedAssetCacheLookup::isPathOfType( string_view path, const AssetTypeDesc& type )
    {
        const bool bBySuffix  = type._bPackDeclared && type._suffixCount > 0;
        const bool bCandidate = bBySuffix ? type.findSuffix( path ) != nullptr : AssetRefBase::isPathOfTarget( path, type );
        if ( bCandidate == false )
            return false;
        // 레지스트리가 경로마다 캐시 전부에 묻는다 — 모든 종류를 훑는 접미사 견주기는 자기 규칙에 맞은 캐시만 한다.
        const AssetTypeRegistry::SuffixMatch match = AssetTypeRegistry::findSuffix( path );
        return match.isMatched() == false || match._pType->_name == type._name;
    }

    Subscription SharedAssetCacheLookup::registerModuleCache( AssetCacheBase& cache, AssetCacheReloadFunction pReload )
    {
        // 모듈 서브시스템은 엔진 서비스가 선 뒤에 선다(`engine::ModuleRegistrationUtil::registerModuleTypes`).
        AssetManager* const pAssetManager = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        if ( pAssetManager == nullptr )
        {
            SW_LOG_ERROR_ID( "SharedAssetCache.NoAssetManager", "Shared asset cache '%#' has no asset manager to register with", cache.getAssetTypeName() );
            return Subscription{};
        }
        return pAssetManager->getCacheRegistry().registerAssetCache( &cache, pReload );
    }

    uint32 SharedAssetCacheLookup::getReloadEpoch()
    {
        const AssetManager* const pAssetManager = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        return pAssetManager != nullptr ? pAssetManager->getCacheRegistry().getReloadEpoch() : 0u;
    }

    void SharedAssetCacheLookup::advanceReloadEpoch()
    {
        AssetManager* const pAssetManager = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        if ( pAssetManager != nullptr )
            pAssetManager->getCacheRegistry().advanceReloadEpoch();
    }

    void SharedAssetCacheLookup::ensureMainThread()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().ensureMainThread();
    }
} // namespace sw
