/**
 * @file ReplicationServerTestAccess.h
 * @brief 테스트가 `ReplicationServer` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Character/Hit/MeleeSweepHistory.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ReplicationServerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ReplicationServerTestAccess @brief `ReplicationServer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReplicationServerTestAccess
    {
        static constexpr const utf8* kClientTableField = "_clientTable";
        static constexpr const utf8* kFindOldestInputTick = "findOldestInputTick";
        static constexpr const utf8* kPopIntent = "popIntent";

        static uint32 getAckedTick( const ReplicationServer& self, int32 connectionID )
        {
            const ReplicationServer::ClientState* const pClient = test::ReflectedFieldRead::readReference<NetConnectionTable<ReplicationServer::ClientState>>( self, kClientTableField ).find( connectionID );
            return pClient != nullptr ? pClient->_ackedTick : 0;
        }
        static optional<uint32> findOldestInputTick( const ReplicationServer& self, int32 connectionID ) { return test::ReflectedMethod<optional<uint32>( int32 )>::call( self, kFindOldestInputTick, connectionID ); }
        static bool             popIntent( ReplicationServer& self, int32 connectionID, uint32 tick, ControlIntent& outIntent, bool& outbExact, vector<MeleeHitClaim>& outListClaim, uint32* pOutPawnNetObjectID = nullptr ) { return test::ReflectedMethod<bool( int32, uint32, ControlIntent&, bool&, vector<MeleeHitClaim>&, uint32* )>::call( self, kPopIntent, connectionID, tick, outIntent, outbExact, outListClaim, pOutPawnNetObjectID ); }
    };
} // namespace sw
