/**
 * @file GimmickSnapshotCodec.h
 * @brief 기믹 상태 묶음(`GimmickStateSnapshot`)을 네트워크 스냅샷(`NetSnapshot`)의 조각 복제 객체로 부호화하고(`encode`) 푸는(`decode`) 코덱입니다.
 * @details 스냅샷은 복제 객체 하나의 상태가 `NetSnapshot::kMaxNetObjectBytes`(255) 바이트까지라서, 회로 하나의 상태가 그보다 크면 조각으로 나눠 연속한 복제 객체 여럿에 싣는다.
 *          회로 `n`(키 순 번호)의 조각 `c` 는 복제 객체 id `firstNetObjectID + n * kMaxChunksPerCircuit + c` 에 들어가고, 바이트는
 *          `u64 ownerKey  u8 chunkIndex  u8 chunkCount  payload[...]` 이다. 조각을 이은 바이트는 그 회로의 `GimmickState` 를 스키마 결합형(`LayoutSerializer::write`,
 *          스키마 해시 64 비트 머리 포함)으로 쓴 것이다. 넷 채널이 핸드셰이크에서 해시를 섞기 전에는 이 머리가 다른 빌드의 바이트를 거절하는 유일한 장치다.
 *          varuint 인코딩이라 상태 값에 따라 길이와 조각 수가 바뀔 수 있다(Delay 의 절대 스텝 번호). 델타 복제는 바뀐 복제 객체만 보낸다. 도는 회로는 상태의 스텝 번호(`GimmickState::_stepIndex`)가 고정 스텝마다 올라 바이트가 계속 바뀐다.
 *          받는 쪽은 `decode` 로 조각을 모아 읽고(`SchemaMismatch` 를 포함한 실패는 그 회로만 건너뛴다) `GimmickStateSnapshot::apply` 로 씬에 적용한다. 조각이 하나라도 빠진 회로는 이번 스냅샷에서 건너뛴다(델타가 못 실은 조각은 다음에 온다).
 *          회로가 늘거나 줄면 번호가 밀려 뒤쪽 복제 객체가 모두 바뀐다 — 회로 집합은 씬을 만들 때 정해지고 플레이 중에는 거의 변하지 않는다고 가정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Network/Session/NetTableID.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct GimmickStateSnapshot;
    class ReplicationServer;

    /**
     * @struct GimmickSnapshotCodec
     * @brief 묶음 ↔ 스냅샷 복제 객체 변환입니다. 상태가 없습니다.
     */
    REFLECT( DevReflect )
    struct SW_KIT_API GimmickSnapshotCodec
    {
        REFLECT_BODY( DevReflect );
        static constexpr uint32 kMaxChunksPerCircuit = 16;
        static constexpr uint32 kChunkHeaderBytes    = 10; ///< ownerKey(8) + chunkIndex(1) + chunkCount(1)
        static constexpr uint32 kChunkPayloadBytes   = static_cast<uint32>( NetSnapshot::kMaxNetObjectBytes ) - kChunkHeaderBytes;
        static constexpr uint32 kMaxCircuitBytes     = kMaxChunksPerCircuit * kChunkPayloadBytes;
        static constexpr uint32 kMaxCircuitCount     = 4096; ///< 복제 객체 id 범위 `[firstNetObjectID, firstNetObjectID + kMaxCircuitCount * kMaxChunksPerCircuit)`

        /** @brief 씬의 회로 상태를 모아(`GimmickStateSnapshot::collect`) 이번 틱 복제 객체로 냅니다(`encode`). 서버 틱의 `beginTick` 과 `endTick` 사이에 부릅니다. */
        static void encodeScene( ReplicationServer& server, const GameObjectManager& manager, uint32 firstNetObjectID, NetObjectTypeID typeID );
        /**
         * @brief 받은 스냅샷의 회로 상태를 씬에 되돌립니다(`decode` 뒤 `GimmickStateSnapshot::apply`).
         * @details 읽지 못한 조각(다른 빌드 · 잘림 · 선언 범위 밖 값), 씬에 없는 회로 키, 노드가 맞지 않는 상태는 적용하지 않는다. 클라이언트가 아직 짓지 않은 하위 레벨의 회로일 수 있어 오류로 보지 않는다.
         * @return 적용한 회로 수입니다.
         */
        static uint32 applyToScene( const NetSnapshot& snapshot, GameObjectManager& manager, uint32 firstNetObjectID, NetObjectTypeID typeID );

    private:
        /**
         * @brief 묶음의 회로마다 조각 복제 객체를 이번 틱 복제 객체로 냅니다(`ReplicationServer::setNetObject`, `beginTick` 과 `endTick` 사이). 싣지 못한 회로가 있으면 한 번 오류를 남깁니다.
         * @param firstNetObjectID 이 묶음에 할당한 복제 객체 id 범위의 시작입니다(게임의 다른 복제 객체와 겹치지 않게 정한다).
         * @param typeID 복제 객체의 종류 번호입니다(클라이언트가 이 복제 객체를 회로 상태로 알아보는 표시).
         * @return 싣지 못한 회로 수입니다: 상태의 바이트가 `kMaxCircuitBytes` 를 넘거나, 선언한 범위 밖 값이 있어 쓰지 못했거나, 회로가 `kMaxCircuitCount` 를 넘는 것.
         */
        FUNCTION( TestCallable )
        static uint32 encode( ReplicationServer& server, const GimmickStateSnapshot& state, uint32 firstNetObjectID, NetObjectTypeID typeID );
        /**
         * @brief 스냅샷의 범위 안 조각 복제 객체(종류 번호가 @p typeID 인 것)를 모아 묶음을 만듭니다. 조각이 빠졌거나 어긋났거나 읽지 못한(다른 빌드, 잘림, 범위 밖) 회로는 건너뜁니다.
         * @return 건너뛴 회로 수입니다.
         */
        FUNCTION( TestCallable )
        static uint32 decode( const NetSnapshot& snapshot, uint32 firstNetObjectID, NetObjectTypeID typeID, GimmickStateSnapshot& outState );
    };
} // namespace sw
