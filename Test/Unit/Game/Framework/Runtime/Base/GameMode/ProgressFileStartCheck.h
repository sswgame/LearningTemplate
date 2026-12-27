/**
 * @file ProgressFileStartCheck.h
 * @brief 진행을 저장하는 디렉터의 시작 검사 테스트입니다 — 진행 파일 이름(`GameModeComponent::_progressFile`)이 있으면 판이 열리고, 없으면 오류를 남기고 열리지 않는다.
 * @details 결함: 이름을 빠뜨린 판이 오류 로그만 남기고 열려 저장 없이 돌았다. 디렉터마다 `startGame` 이 `PlayerStatsSubsystem::findProgressFileName` 을 보므로 저장하는 디렉터마다 케이스 하나가 이것을 부른다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"

namespace sw::test
{
    struct ProgressFileStartCheck
    {
        static constexpr const utf8* kField = "_progressFile"; ///< `GameModeComponent` 의 씬 칸 이름

        /**
         * @brief 이름을 적은 @p gameMode 가 열리는지 보고, 이름을 지운 뒤에는 오류를 남기고 열리지 않는지 봅니다.
         * @details 부르는 쪽이 게임 범위를 걸고 판이 열리는 씬 칸(이름 포함)을 채워 둔다. 앞 절반이 열리므로 뒤 절반을 막은 것은 이름 하나다.
         */
        static void run( GameObjectManager& manager, GameModeComponent& gameMode )
        {
            manager.beginPlay();
            SW_EXPECT_TRUE( gameMode.isStarted() );
            manager.endPlay();
            SW_EXPECT_LOG( "PlayerStatsSubsystem.ProgressFileInvalid" );
            ReflectedFieldRead::write( gameMode, kField, string{} );
            manager.beginPlay();
            SW_EXPECT_FALSE( gameMode.isStarted() );
            manager.endPlay();
        }

        /**
         * @brief 콘텐츠의 카탈로그 @p catalogPath 를 게임 범위에 걸고(게임 기능이 거는 것과 같은 칸), @p pDirectorXML 로 읽은 디렉터 @p TDirector 에 `run` 을 돌립니다.
         * @details 디렉터가 범위에서 받는 카탈로그가 하나뿐인 키트가 쓴다. 디렉터 글은 그 콘텐츠로 열리는 씬의 칸을 그대로 적는다.
         */
        template <typename TDirector, typename TCatalog>
        static void runOnCatalog( string_view catalogPath, const utf8* pDirectorXML )
        {
            const shared_ptr<const TCatalog> pCatalog = SharedAssetCache<TCatalog>::acquire( catalogPath ).snapshot();
            SW_REQUIRE_TRUE( pCatalog != nullptr );
            RecordingSoundPlayer soundPlayer;
            SubsystemCollection  scope;
            SW_REQUIRE_TRUE( scope.registerBorrowed<ISoundPlayer>( &soundPlayer ) && scope.registerBorrowed<const TCatalog>( pCatalog.get() ) );
            GameObjectManager manager;
            TDirector* const  pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<TDirector>();
            SW_REQUIRE_TRUE( pGameMode != nullptr );
            SW_REQUIRE_TRUE( XMLSerializer::deserialize( pGameMode, *TDirector::StaticType(), pDirectorXML ).isRead() );
            const game::ScopedGameScope scopedScope( scope );
            run( manager, *pGameMode );
        }
    };
} // namespace sw::test
