/**
 * @file ProgressFileFixture.h
 * @brief 임시 폴더의 파일 저장소에 플랫폼을 세운 `PlayerStatsSubsystem` 을 만드는 테스트 픽스처와, 그것을 게임 범위에 건 실행 하나입니다(진행 파일을 파일까지 왕복시키는 테스트가 쓴다).
 */
#pragma once
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/LocalStoreContract.h"

namespace sw::test
{
    /** @brief 폴더 하나의 파일 저장소에 플랫폼을 세운 통계 서브시스템을 만듭니다(게임 인스턴스가 넣는 것과 같은 바닥 · 같은 입구). 다시 만들면 같은 폴더를 읽는 다시 켠 실행이다. */
    struct ProgressFileFixture
    {
        static constexpr const utf8* kField = "_progressFile"; ///< `GameModeComponent` 의 씬 칸 이름

        LocalStoreSealParts _seal;
        AbsolutePath        _root;
        GameSettings        _settings; ///< 통계 카탈로그를 적지 않았다 — 통계 · 업적은 서지 않고 진행 파일만 오간다

        /** @param scratchName 케이스 폴더 아래 저장소 폴더 이름입니다(`makeScratchPath`). */
        explicit ProgressFileFixture( string_view scratchName )
            : _seal{}
            , _root{ makeScratchPath( scratchName ) }
            , _settings{}
        {
        }

        unique_ptr<PlayerStatsSubsystem> makeStats()
        {
            unique_ptr<ILocalStore>          store = make_unique<ThreadedLocalStore>( make_unique<FileLocalStoreBackend>( _root ), _seal.makeSealContext() );
            unique_ptr<PlayerStatsSubsystem> stats = make_unique<PlayerStatsSubsystem>( _settings );
            stats->setPlatform( make_unique<LocalPlatformServices>( std::move( store ) ) );
            return stats;
        }
    };

    /** @brief 통계 서브시스템을 게임 범위에 건 실행 하나입니다. 소멸이 남은 쓰기를 마치므로, 같은 픽스처로 다시 만들면 다시 켠 실행이다. */
    struct ProgressFileRun
    {
        unique_ptr<PlayerStatsSubsystem> _stats;
        SubsystemCollection              _scope;
        game::ScopedGameScope            _scopedScope; ///< 뒤에 선언해 범위보다 먼저 풀린다

        explicit ProgressFileRun( ProgressFileFixture& fixture )
            : _stats{ fixture.makeStats() }
            , _scope{}
            , _scopedScope{ _scope }
        {
            SW_EXPECT_TRUE( _scope.registerBorrowed<PlayerStatsSubsystem>( _stats.get() ) );
        }
    };
} // namespace sw::test
