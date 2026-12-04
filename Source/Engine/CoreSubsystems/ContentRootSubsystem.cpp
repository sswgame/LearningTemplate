#include "pch.h"

#include "Engine/CoreSubsystems/ContentRootSubsystem.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Config/GameSelection.h"
#include "Engine/Config/PlatformConfigOverride.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/CoreSubsystems/CrashHandlerSubsystem.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 구성 때 베이크한 `EngineConfig.json` 사본(이 플랫폼의 덮어쓰기를 덮은 것, `PlatformConfigOverride`)의 `_listAssetSearchPriority` 입니다.
         * @details 못 읽으면 이유를 오류로 남기고 빈 목록이다. 설정 표와 같은 합친 글을 읽어야 플랫폼이 검색 순서를 바꿨을 때 두 곳이 다른 순서를 보지 않는다.
         *          경로 서비스(`AssetPaths`, 콘텐츠 층)는 설정을 모른다. 설정을 읽는 이 소유자가 값을 넘긴다(언리얼 FPaths 도 설정 파일을 읽지 않는다).
         */
        vector<string> readBaseSearchPriority()
        {
            string composed;
            if ( PlatformConfigOverride::composeBakedEngineConfig( composed ) == false )
            {
                SW_LOG_ERROR_ID( "AssetPaths.BasePriorityInvalid", "EngineConfig.json (configure-time copy) could not take its platform override - the override error was logged" );
                return {};
            }
            JSONDocument document;
            if ( document.parse( composed, "EngineConfig.json (configure-time copy)" ) == false )
            {
                SW_LOG_ERROR_ID( "AssetPaths.BasePriorityInvalid", "EngineConfig.json (configure-time copy) could not be parsed: %#", document.getLastError() );
                return {};
            }
            vector<string>  listPriority;
            const JSONValue priority = document.getRoot().get( "_listAssetSearchPriority" );
            for ( size_t index = 0; index < priority.size(); ++index )
            {
                listPriority.push_back( priority.at( index ).asString() );
            }
            if ( listPriority.empty() )
                SW_LOG_ERROR_ID( "AssetPaths.BasePriorityInvalid", "EngineConfig.json has no _listAssetSearchPriority - asset paths cannot be initialized" );
            return listPriority;
        }
    } // namespace

    ContentRootSubsystem::ContentRootSubsystem( CrashHandlerSubsystem& crashHandler )
        : _crashHandler{ crashHandler }
        , _assetComposition{}
        , _assetPaths{}
        , _assetTags{ _assetComposition }
        , _domainUnmountedSubscription{ _assetPaths.onDiskDomainUnmounted().add( SW_DELEGATE_METHOD( Delegate<void( string_view )>, &AssetComposition::removeDomain, &_assetComposition ) ) }
    {
    }

    SubsystemInitResult ContentRootSubsystem::initializeSubsystem()
    {
        if ( _crashHandler.isCrashReporterProcess() )
            return SubsystemInitResult::Succeeded;
        if ( _assetPaths.initialize( readBaseSearchPriority() ) == false )
        {
            SW_LOG_ERROR_ID( "ContentRootSubsystem.ContentRootNotFound", "Content root not found - run from a location that contains Content/." );
            return SubsystemInitResult::Failed;
        }
        // 빌드의 게임을 적는다 — 모듈 카탈로그 · 게임 프리셋을 읽기 전이어야 한다.
        if ( GameSelection::select() == false )
            return SubsystemInitResult::Failed;
        _crashHandler.getHandler().setContextValue( "Game", GameSelection::getName().c_str() );
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> ContentRootSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { CrashHandlerSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw

namespace sw
{
    // 이 서브시스템이 든 에셋 경로 상태의 서브시스템 칸(경로 표 · 검색 우선순위 · 붙인 디스크 도메인 · 해석 캐시). 워커(디코드 · 쿠킹)도 경로를 풀므로 칸으로 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( AssetPaths, GameVisible );
    // 에셋 조건 태그(게임 코드가 `flag` · `feature` 축을 켠다)와 합성 기록 · 덮어쓰기 층(모드 세션이 층을 얹는다). 로드 워커도 읽으므로 칸으로 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( AssetTags, GameVisible );
    SW_ENGINE_SUBSYSTEM_SLOT( AssetComposition, GameVisible );
} // namespace sw
