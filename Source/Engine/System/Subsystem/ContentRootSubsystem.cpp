#include "pch.h"

#include "Engine/System/Subsystem/ContentRootSubsystem.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetSearchOrder.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/System/Config/GameSelection.h"
#include "Engine/System/Config/PlatformConfigOverride.h"
#include "Engine/System/Subsystem/CrashHandlerSubsystem.h"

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
            const expected<AssetSearchOrder> order = AssetSearchOrder::make( listPriority );
            if ( order.has_value() )
                return listPriority;
            SW_LOG_ERROR_ID( "AssetPaths.BasePriorityInvalid", "EngineConfig.json - %# - asset paths cannot be initialized", order.error() );
            return {};
        }
    } // namespace

    ContentRootSubsystem::ContentRootSubsystem( CrashHandlerSubsystem& crashHandler, const IContentFileSource* pFileSource )
        : _crashHandler{ crashHandler }
        , _assetComposition{}
        , _assetPaths{}
        , _assetTags{ _assetComposition }
        , _domainUnmountedSubscription{ _assetPaths.onDiskDomainUnmounted().add( SW_DELEGATE_METHOD( Delegate<void( string_view )>, &AssetComposition::removeDomain, &_assetComposition ) ) }
        , _fileSourceSubscription{ _assetPaths.setFileSource( pFileSource ) }
    {
    }

    SubsystemInitResult ContentRootSubsystem::initializeSubsystem()
    {
        if ( _crashHandler.isCrashReporterProcess() )
            return SubsystemInitResult::Succeeded;
        // 실패 원인(검색 순서가 없음)은 `initialize` · `readBaseSearchPriority` 가 남겼다. 여기서 다른 원인을 덧붙여 적지 않는다.
        if ( _assetPaths.initialize( readBaseSearchPriority() ) == false )
            return SubsystemInitResult::Failed;
        _crashHandler.getHandler().setContextValue( CrashContextKey::Game, GameSelection::getName().c_str() );
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> ContentRootSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { CrashHandlerSubsystem::kSubsystemName };
        return kArrDependency;
    }

    // 이 서브시스템이 든 에셋 경로 상태의 서브시스템 칸(경로 표 · 검색 우선순위 · 붙인 디스크 도메인 · 해석 캐시). 워커(디코드 · 쿠킹)도 경로를 풀므로 칸으로 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( AssetPaths );
    // 에셋 조건 태그(게임 코드가 `flag` · `feature` 축을 켠다)와 합성 기록 · 덮어쓰기 층(모드 세션이 층을 얹는다). 로드 워커도 읽으므로 칸으로 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( AssetTags );
    SW_ENGINE_SUBSYSTEM_SLOT( AssetComposition );
} // namespace sw
