#include "pch.h"

#include "Engine/System/Subsystem/ContentRootSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetSearchOrder.h"
#include "Engine/System/Config/BakedEngineConfig.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/GameSelection.h"
#include "Engine/System/Subsystem/CrashHandlerSubsystem.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 구성 때 베이크한 `EngineConfig.json` 사본(이 플랫폼의 덮어쓰기를 덮은 것, `BakedEngineConfig`)의 `_assetSearch` 입니다.
         * @details 못 읽으면 이유를 오류로 남기고 빈 목록이다. 설정 표와 같은 합친 글을 읽어야 플랫폼이 검색 순서를 바꿨을 때 두 곳이 다른 순서를 보지 않는다.
         *          경로 서비스(`AssetPaths`, 콘텐츠 층)는 설정을 모른다. 설정을 읽는 이 소유자가 값을 넘긴다(언리얼 FPaths 도 설정 파일을 읽지 않는다).
         */
        vector<string> readBaseSearchPriority()
        {
            const expected<AssetSearchSettings> settings = BakedEngineConfig::readSection<AssetSearchSettings>( "_assetSearch" );
            if ( settings.has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetPaths.BasePriorityInvalid", "%# - asset paths cannot be initialized", settings.error() );
                return {};
            }
            const expected<AssetSearchOrder> order = AssetSearchOrder::make( settings->_listAssetSearchPriority );
            if ( order.has_value() )
                return settings->_listAssetSearchPriority;
            SW_LOG_ERROR_ID( "AssetPaths.BasePriorityInvalid", "EngineConfig.json - %# - asset paths cannot be initialized", order.error() );
            return {};
        }
    } // namespace

    ContentRootSubsystem::ContentRootSubsystem( CrashHandlerSubsystem& crashHandler, const IContentFileSource* pFileSource )
        : _crashHandler{ crashHandler }
        , _assetIOPolicy{}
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
        _crashHandler.getHandler().setContextValue( &CrashContextKeys::_pGame, GameSelection::getName().c_str() );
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
    // 읽기 · 저장 정책의 사본. 로드 워커가 읽기마다 깊이 상한을 뜬다.
    SW_ENGINE_SUBSYSTEM_SLOT( AssetIOPolicy );
} // namespace sw
