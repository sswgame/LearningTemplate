#include "pch.h"

#include "Engine/CoreSubsystems/ContentRootSubsystem.h"

#include "Engine/Config/GameSelection.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/CoreSubsystems/CrashHandlerSubsystem.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"

namespace sw
{
    ContentRootSubsystem::ContentRootSubsystem( CrashHandlerSubsystem& crashHandler )
        : _crashHandler{ crashHandler }
        , _assetComposition{}
        , _assetPaths{ _assetComposition }
        , _assetTags{ _assetComposition }
    {
    }

    SubsystemInitResult ContentRootSubsystem::initializeSubsystem()
    {
        if ( _crashHandler.isCrashReporterProcess() )
            return SubsystemInitResult::Succeeded;
        if ( _assetPaths.initialize() == false )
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
