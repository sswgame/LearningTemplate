/**
 * @file RollbackFightingGameModeComponent.h
 * @brief 격투 미니게임(fighting)의 디렉터 — 혼자 하면 격투 키트의 디렉터 그대로이고, 넷 세션이 열려 있으면 두 사람이 버튼 한 바이트만 나누는 롤백 대전입니다.
 * @details 격투 키트(`Game_Fighting`)와 락스텝 키트(`Game_NetLockstep`)를 섞는 게임 몫이다(키트끼리는 서로 모른다). 서버(리슨 호스트)가 0 번(왼쪽), 붙은 클라이언트가 1 번(오른쪽)을 쥐고
 *          컴퓨터 상대는 쓰지 않는다. 클라이언트의 승패는 자기 번호 기준이다(`getLocalPlayer`). HUD 와 카메라는 키트 그대로라 0 번 기준이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"
#include "Game/Samples/Hub/Fighting/FightingRollbackSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RollbackFightingGameModeComponent
     * @brief 넷 세션이 열렸으면 두 프로세스가 같은 프레임을 롤백으로 맞춰 돕니다. 판 끝 · 소리는 모든 입력이 확인된 프레임의 알림만 냅니다.
     */
    REFLECT( Category = "Fighting", DisplayName = "Rollback Fighting Game Mode", Tooltip = "Runs the fighting match; with an open net session two players share only their buttons (rollback)" )
    class RollbackFightingGameModeComponent : public FightingGameModeComponent
    {
    public:
        REFLECT_BODY();

        RollbackFightingGameModeComponent();
        ~RollbackFightingGameModeComponent() override;

        /** @brief 롤백을 닫고 판을 끝냅니다. */
        void onEndPlay() override;
        /** @brief 두 피어가 버튼을 나눠 같은 판을 돈다 — 클라이언트도 입력을 낸다. */
        bool isSimulatedOnEveryPeer() const override { return true; }

        /** @brief 롤백 세션이 돌린 프레임 수입니다. 롤백 대전이 아니면 값이 없습니다. */
        FUNCTION( Watch = "FightingRollback.Frame", Tooltip = "Frame the rollback match reached (no value outside a network match)" )
        optional<int32> findRollbackFrame() const;
        /** @brief 이 프로세스가 맡은 플레이어입니다(0 서버, 1 클라이언트). 롤백 대전이 아니면 값이 없습니다. */
        FUNCTION( Watch = "FightingRollback.Player", Tooltip = "Player this process runs in the network match (0 host, 1 client; no value outside one)" )
        optional<int32> findRollbackPlayer() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               advanceStep( bool bAutoPlay ) override;
        int32              getLocalPlayer() const override { return _rollback.getLocalPlayer(); }
        void               pollMatchEvents( vector<FightingEvent>& outListEvent ) override;

    private:
        PROPERTY( Transient )
        FightingRollbackSession _rollback; ///< 2 인 대전(넷 세션이 열렸을 때)의 롤백. 판 상태가 아니라 세이브에 싣지 않는다
    };
} // namespace sw
