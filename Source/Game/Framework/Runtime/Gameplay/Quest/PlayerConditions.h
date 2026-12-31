/**
 * @file PlayerConditions.h
 * @brief 플레이어 한 명의 상태(플래그 · 평판 · 일지 · 달력 · 지갑 · 가방 · 수배)를 조건 · 동작 문맥의 칸으로 옮기는 한 곳입니다. 편성 · 육성 · 일지 · 대화 · 상점이 함께 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Gameplay/Behavior/GameActionCall.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class GameplayContext;
    class GameStateComponent;
    struct IItemCollector;
    class QuestLog;
    class ReputationState;
    class WalletComponent;
    struct IWantedLevelSource;

    /** @brief 조건(`reputation` · `reputationTier`)이 읽는 그 플레이어의 평판입니다. */
    struct ReputationContextKey
    {
        using Type                      = const ReputationState;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "REPR" );
    };

    /** @brief 동작(`reputation.add` · `reputation.act`)이 쓰는 그 플레이어의 평판입니다. */
    struct ReputationWriteContextKey
    {
        using Type                      = ReputationState;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "REPW" );
    };

    /** @brief 동작이 날짜(하루 · 주 횟수)를 읽는 월드 상태입니다. */
    struct PlayerWorldContextKey
    {
        using Type                      = const GameStateComponent;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "PWLD" );
    };

    /** @brief 조건 `hasItem` 이 읽는 그 플레이어의 가방입니다. */
    struct PlayerBagContextKey
    {
        using Type                      = const IItemCollector;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "PBAG" );
    };

    /** @brief 조건 `wanted` 가 읽는 씬의 수배 단계입니다. */
    struct WantedLevelContextKey
    {
        using Type                      = const IWantedLevelSource;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "WNTD" );
    };

    /**
     * @brief 플레이어 문맥을 채웁니다. 열리지 않은 상태는 칸을 두지 않아 조건은 "모름"(거짓), 동작은 실패입니다.
     * @details 평판 · 일지 · 지갑 · 가방은 플레이어 오브젝트의 것이고, 없으면 그 폰을 쥔 조종자의 것입니다(동작이 주는 곳과 조건이 읽는 곳이 같다).
     */
    struct SW_GAME_API PlayerConditions
    {
        /** @brief 읽기 칸을 채웁니다. 플래그는 선언한 범위(판 · @p player 의 파티 · @p player)의 것입니다. */
        static void fill( const GameObject& player, const GameObjectManager* pManager, GameplayContext& outContext );
        /** @brief 읽기 칸에 쓰기 칸(플래그 · 평판)을 더합니다. 넷 클라이언트의 월드에서는 둘 다 쓰지 못합니다. 게임 스레드에서 부릅니다. */
        static void fillForActions( GameObject& player, const GameObjectManager* pManager, GameplayContext& outContext );
        /** @brief `;` 로 나눈 동작 글을 @p outListCall 에 읽습니다. 틀린 글은 오류를 남기고 건너뛰며, 하나라도 있으면 false 입니다. */
        [[nodiscard]] static bool compileCalls( string_view text, string_view sourceName, vector<GameActionCall>& outListCall );
        /** @brief @p player 를 대상 · 출처로 동작을 차례대로 부릅니다. 게임 스레드, 틱 밖. */
        static void invokeForPlayer( GameObject& player, const GameObjectManager* pManager, const vector<GameActionCall>& listCall );
    };
} // namespace sw
