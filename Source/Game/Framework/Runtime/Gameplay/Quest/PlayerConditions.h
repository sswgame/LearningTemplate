/**
 * @file PlayerConditions.h
 * @brief 플레이어 한 명의 상태(플래그 · 평판 · 일지 · 달력)를 조건 · 동작 문맥의 칸으로 옮기는 한 곳입니다. 편성 · 육성 · 일지 · 대화 · 상점이 함께 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/string_view.h"

#include "Engine/Gameplay/Behavior/GameActionCall.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class GameplayContext;
    class GameStateComponent;
    class QuestLog;
    class ReputationState;

    /** @brief 조건(`reputation` · `reputationTier`)이 읽는 그 플레이어의 평판입니다. */
    struct ReputationSlot
    {
        using Type                      = const ReputationState;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "REPR" );
    };

    /** @brief 동작(`reputation.add` · `reputation.act`)이 쓰는 그 플레이어의 평판입니다. */
    struct ReputationWriteSlot
    {
        using Type                      = ReputationState;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "REPW" );
    };

    /** @brief 조건 `questDone` 이 읽는 그 플레이어의 일지입니다. */
    struct PlayerQuestSlot
    {
        using Type                      = const QuestLog;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "PQST" );
    };

    /** @brief 동작이 날짜(하루 · 주 횟수)를 읽는 월드 상태입니다. */
    struct PlayerWorldSlot
    {
        using Type                      = const GameStateComponent;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "PWLD" );
    };

    /** @brief 플레이어 문맥을 채웁니다. 열리지 않은 상태는 칸을 두지 않아 조건은 "모름"(거짓), 동작은 실패입니다. */
    struct SW_GAME_API PlayerConditions
    {
        /** @brief 읽기 칸을 채웁니다. 플래그는 월드 플래그, 월드 상태가 없는 씬은 @p player 의 진행 플래그입니다. */
        static void fill( const GameObject& player, const GameObjectManager* pManager, GameplayContext& outContext );
        /** @brief 읽기 칸에 쓰기 칸(월드 플래그 · 평판)을 더합니다. 게임 스레드에서 부릅니다. */
        static void fillForActions( GameObject& player, const GameObjectManager* pManager, GameplayContext& outContext );
        /** @brief `;` 로 나눈 동작 글을 @p outListCall 에 읽습니다. 틀린 글은 오류를 남기고 건너뜁니다. */
        static void compileCalls( string_view text, string_view sourceName, vector<GameActionCall>& outListCall );
        /** @brief @p player 를 대상 · 출처로 동작을 차례대로 부릅니다. 게임 스레드, 틱 밖. */
        static void invokeForPlayer( GameObject& player, const GameObjectManager* pManager, const vector<GameActionCall>& listCall );
    };
} // namespace sw
