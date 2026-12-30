/**
 * @file ServerPawnSlot.h
 * @brief 서버 권위 폰 하나의 공통 칸과 한 서버 틱의 입력 꺼내기입니다. 게임의 접속별 폰 목록 항목이 이것을 잇고 게임 몫(아바타 · 자리 · 계정 · 점수)을 더합니다.
 * @details 접속마다 폰 하나와 그 폰을 쥔 원격 조종자를 세우고, 서버 틱마다 그 연결의 입력을 차례로 꺼내 한 명령씩 돌린다(언리얼 서버의 `ServerMove` 검증 —
 *          받은 SavedMove 를 하나씩 다시 돌려 권위 자리를 정한다). 명령마다 바닥 틱(`MovingPlatformTickOffset`)을 그 명령의 틱으로 맞추는 것까지가 공통이다.
 *          누가 폰을 받는지(허브는 아바타 세션, 사격장은 자리 · 계정)와 한 명령의 판정(허브 규칙의 자리 승인, 사격 · 근접 주장)은 게임이 넘긴다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/PawnNetSession.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h"

#include <utility>

namespace sw
{
    class GameObjectManager;
    class PawnComponent;
    class RemoteControllerComponent;

    /**
     * @struct ServerPawnSlot
     * @brief 서버의 접속별 폰 하나입니다. 게임 스레드에서만 씁니다.
     */
    struct SW_KIT_API ServerPawnSlot
    {
        GameObjectHandle         _object{};           ///< 몸. 세우기 전이거나 거뒀으면 비었다
        GameObjectHandle         _remoteController{}; ///< 폰을 쥔 원격 조종자 오브젝트(언리얼 서버가 접속마다 세우는 PlayerController 자리)
        int64                    _floorTick{ 0 };     ///< 마지막으로 꺼낸 명령의 바닥 틱(바닥 기준 자리를 이 자세로 잰다)
        int32                    _connectionID{ constant::InvalidIndex::kInt32 };
        MovingPlatformTickOffset _floorTickOffset{}; ///< 서버가 정해 소유자 상태로 보낸다

        bool hasConnection() const { return _connectionID >= 0; }

        /**
         * @brief 이 연결이 보낸 입력을 @p session 의 지금 틱에 꺼낼 수 있는 만큼 차례로 꺼내 한 명령씩 돌립니다. 연결이 없으면 아무것도 꺼내지 않습니다.
         * @details 명령마다 바닥 차이를 고치고 `_floorTick` 을 그 명령의 바닥 틱으로 둔 뒤 @p step( const PawnNetInput&, previousFloorTick ) 을 부른다. previousFloorTick 은 앞 명령의 바닥 틱이고 모르면 없음이다.
         *          서버가 차이를 다시 맞추면(`MovingPlatformTickOffset::kMaxDrift` 초과) 두 명령의 바닥 틱이 한 틱보다 멀어, 바닥을 앞 틱에서 실어야 선 몸이 미끄러지지 않는다(`ScopedMovingPlatformPose::beginTick`).
         * @return 마지막으로 꺼낸 입력 틱입니다. 입력이 오지 않았으면 없음입니다(언리얼 서버처럼 원격 폰은 입력이 올 때까지 그 자리다).
         */
        template <typename TStep>
        optional<uint32> pollIntents( PawnNetSession& session, TStep&& step )
        {
            PawnNetInput     input;
            optional<uint32> lastTick{};
            optional<uint32> inputTick = hasConnection() ? session.getServer().popNextIntent( _connectionID, input._intent, input._pawnNetObjectID, input._listClaim ) : nullopt;
            while ( inputTick.has_value() )
            {
                lastTick                                = inputTick;
                input._inputTick                        = *inputTick;
                const optional<int64> previousFloorTick = _floorTickOffset.isKnown() ? optional<int64>{ _floorTick } : nullopt;
                _floorTick                              = _floorTickOffset.update( session.getTick(), *inputTick );
                step( std::as_const( input ), previousFloorTick );
                inputTick = session.getServer().popNextIntent( _connectionID, input._intent, input._pawnNetObjectID, input._listClaim );
            }
            return lastTick;
        }

        /** @brief 폰을 쥔 원격 조종자입니다. 아직 세우지 않았거나 거뒀으면 nullptr 입니다. */
        RemoteControllerComponent* findRemoteController( const GameObjectManager& manager ) const;
        /**
         * @brief 이 연결의 원격 조종자를 세워 @p pawn 을 쥐입니다 — 폰의 소유 연결(`PawnComponent::findInputConnection`)이 여기서 잡힌다. 세우지 못하면 오류를 남기고 nullptr 입니다.
         * @details 언리얼 서버가 접속마다 PlayerController 를 세우는 자리다. 존재는 접속이 정하므로 스트리밍 셀이 내리지 않는다.
         */
        [[nodiscard]] RemoteControllerComponent* spawnRemoteController( GameObjectManager& manager, const hashed_string& objectName, PawnComponent& pawn );
        /** @brief 원격 조종자와 몸을 거둡니다(이미 없으면 그대로). 몸을 씬의 것으로 둔 자리(사격장 자리 0)에는 부르지 않습니다. */
        void destroyObjects( GameObjectManager& manager ) const;
    };
} // namespace sw
