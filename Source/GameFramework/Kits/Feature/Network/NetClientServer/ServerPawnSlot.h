/**
 * @file ServerPawnSlot.h
 * @brief 서버 권위 폰 하나의 공통 칸과 한 서버 틱의 입력 꺼내기입니다. 게임의 접속별 폰 목록 항목이 이것을 잇고 게임 몫(아바타 · 자리 · 계정 · 점수)을 더합니다.
 * @details 접속마다 폰 하나와 그 폰을 쥔 원격 조종자를 세우고, 서버 틱마다 그 연결의 입력을 차례로 꺼내 한 명령씩 돌린다(언리얼 서버의 `ServerMove` 검증 —
 *          받은 SavedMove 를 하나씩 다시 돌려 권위 자리를 정한다). 명령마다 바닥 틱(`TickedFloorOffset`)을 그 명령의 틱으로 맞추는 것까지가 공통이다.
 *          누가 폰을 받는지(허브는 아바타 세션, 사격장은 자리 · 계정)와 한 명령의 판정(허브 규칙의 자리 승인, 사격 · 근접 주장)은 게임이 넘긴다.
 *          허브 폰(`HubPawnReplicationComponent`)과 사격장 몸(`ShooterNetPawnComponent`)이 같은 칸 · 같은 꺼내기 고리를 따로 적었다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"

#include "Engine/Foundation/GameObjectHandle.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "GameFramework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"
#include "GameFramework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "GameFramework/Runtime/Gameplay/Gimmick/Movement/TickedFloorStep.h"

namespace sw
{
    /**
     * @struct ServerPawnSlot
     * @brief 서버의 접속별 폰 하나입니다. 게임 스레드에서만 씁니다.
     */
    struct ServerPawnSlot
    {
        GameObjectHandle _object{};           ///< 몸. 세우기 전이거나 거뒀으면 비었다
        GameObjectHandle _remoteController{}; ///< 폰을 쥔 원격 조종자 오브젝트(언리얼 서버가 접속마다 세우는 PlayerController 자리)
        int64            _floorTick{ 0 };     ///< 마지막으로 꺼낸 명령의 바닥 틱(바닥 기준 자리를 이 자세로 잰다)
        int32            _connectionID{ constant::invalid_index::kInt32 };
        int32            _floorTickOffset{ 0 }; ///< 입력 틱 → 바닥 틱 차이(`TickedFloorOffset`, 서버가 정해 소유자 상태로 보낸다)
        uint8            _bFloorTickKnown{ SW_FALSE };

        bool hasConnection() const { return _connectionID >= 0; }

        /**
         * @brief 이 연결이 보낸 입력을 서버 틱 @p serverTick 에 꺼낼 수 있는 만큼 차례로 꺼내 @p step( inputTick ) 으로 한 명령씩 돌립니다. 연결이 없으면 아무것도 꺼내지 않습니다.
         * @details 꺼낸 의도 · 폰 번호 · 맞음 주장은 @p outIntent · @p outPawnNetObjectID · @p outListClaim 에 있다(@p step 이 읽는다). 명령마다 바닥 차이를 고치고
         *          `_floorTick` 을 그 명령의 바닥 틱(모르면 @p unknownFloorTick)으로 둔 뒤 @p step( inputTick, previousFloorTick ) 을 부른다. previousFloorTick 은 앞 명령의 바닥 틱이고 모르면 없음이다.
         *          서버가 차이를 다시 맞추면(`TickedFloorOffset::kMaxDrift` 초과) 두 명령의 바닥 틱이 한 틱보다 멀어, 바닥을 앞 틱에서 실어야 선 몸이 미끄러지지 않는다(`TickedFloorStep::beginTick`).
         * @return 마지막으로 꺼낸 입력 틱입니다. 입력이 오지 않았으면 없음입니다(언리얼 서버처럼 원격 폰은 입력이 올 때까지 그 자리다).
         */
        template <typename TStep>
        optional<uint32> pollIntents( ReplicationServer& server, uint32 serverTick, int64 unknownFloorTick, ControlIntent& outIntent, uint32& outPawnNetObjectID, vector<MeleeHitClaim>& outListClaim, TStep&& step )
        {
            optional<uint32> lastTick{};
            optional<uint32> inputTick = hasConnection() ? server.popNextIntent( _connectionID, outIntent, outPawnNetObjectID, outListClaim ) : nullopt;
            while ( inputTick.has_value() )
            {
                lastTick                                = inputTick;
                const optional<int64> previousFloorTick = _bFloorTickKnown == SW_TRUE ? optional<int64>{ _floorTick } : nullopt;
                TickedFloorOffset::update( serverTick, *inputTick, _floorTickOffset, _bFloorTickKnown );
                _floorTick = TickedFloorOffset::findTick( _floorTickOffset, _bFloorTickKnown, *inputTick ).value_or( unknownFloorTick );
                step( *inputTick, previousFloorTick );
                inputTick = server.popNextIntent( _connectionID, outIntent, outPawnNetObjectID, outListClaim );
            }
            return lastTick;
        }

        /** @brief 원격 조종자와 몸을 거둡니다(이미 없으면 그대로). 몸을 씬의 것으로 둔 자리(사격장 자리 0)에는 부르지 않습니다. */
        void destroyObjects( GameObjectManager& manager ) const
        {
            GameObject* const pController = manager.resolveGameObject( _remoteController );
            if ( pController != nullptr )
                manager.destroyGameObject( pController );
            GameObject* const pObject = manager.resolveGameObject( _object );
            if ( pObject != nullptr )
                manager.destroyGameObject( pObject );
        }
    };
} // namespace sw
