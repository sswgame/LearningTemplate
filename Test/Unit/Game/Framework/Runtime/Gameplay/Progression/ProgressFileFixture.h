/**
 * @file ProgressFileFixture.h
 * @brief 임시 폴더의 파일 저장소에 플랫폼을 세운 `PlayerStatsSubsystem` 을 만드는 테스트 픽스처와, 그것을 게임 범위에 건 실행 하나입니다(진행 파일을 파일까지 왕복시키는 테스트가 쓴다).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Content/AssetID.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackendTestAccess.h"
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

        /** @param scratchName 케이스 폴더 아래 저장소 폴더 이름입니다(`TestRunner::makeScratchPath`). */
        explicit ProgressFileFixture( string_view scratchName )
            : _seal{}
            , _root{ TestRunner::makeScratchPath( scratchName ) }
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

        /** @brief 통계 카탈로그를 적은 설정(Hub)을 읽습니다 — 이 뒤에 만든 서브시스템에는 통계 · 업적이 선다. */
        [[nodiscard]] bool loadStatSettings()
        {
            string hubSettingsPath;
            return GamePackDataUtil::tryMakeTypePath( "game", "gamesettings", hubSettingsPath ) && _settings.loadFromAsset( AssetID{ hubSettingsPath } ) && _settings._statCatalog.isSet();
        }

        /** @brief 플랫폼 클라우드 파일 @p pFileName 의 봉투를 깨고 그 바이트를 @p outBytes 에 돌려줍니다(저장소는 Corrupt 로 답한다 — 한 번만 쓴 슬롯이라 직전 세대가 없다). */
        [[nodiscard]] bool corruptCloudFile( const utf8* pFileName, vector<uint8>& outBytes ) const
        {
            outBytes = { 0xDE, 0xAD, 0xBE, 0xEF };
            return FileUtil::writeFile( makeCloudPath( pFileName ), outBytes.data(), outBytes.size() ).has_value();
        }

        /** @brief 플랫폼 클라우드 파일 @p pFileName 이 저장소에서 놓인 경로입니다. */
        [[nodiscard]] AbsolutePath makeCloudPath( const utf8* pFileName ) const
        {
            return sw::FileLocalStoreBackendTestAccess::makeSlotPath( FileLocalStoreBackend{ _root }, LocalPlatformServices::makeCloudSlotName( pFileName ) );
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
