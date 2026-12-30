/**
 * @file NetSimulationHarnessTestAccess.h
 * @brief 테스트가 `NetSimulationHarness` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "NetSimulationHarnessTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NetSimulationHarnessTestAccess @brief `NetSimulationHarness` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSimulationHarnessTestAccess
    {
        static constexpr const utf8* kStep              = "step";
        static constexpr const utf8* kRemoveClient      = "removeClient";
        static constexpr const utf8* kServerField       = "_pServer";
        static constexpr const utf8* kListClientField   = "_listClient";
        static constexpr const utf8* kSetLinkConditions = "setLinkConditions";
        static constexpr const utf8* kFindClient        = "findClient";

        static optional<uint32> stepUntil( NetSimulationHarness& self, bool ( *pPredicate )( const NetSimulationHarness&, void* ), void* pContext, uint32 maxTicks )
        {
            SW_ASSERT( pPredicate != nullptr );
            for ( uint32 index = 0; index <= maxTicks; ++index )
            {
                if ( pPredicate( self, pContext ) )
                    return index;
                if ( index < maxTicks )
                    test::ReflectedMethod<void()>::call( self, kStep );
            }
            return nullopt;
        }
        static void                removeClient( NetSimulationHarness& self, int32 worldIndex ) { test::ReflectedMethod<void( int32 )>::call( self, kRemoveClient, worldIndex ); }
        static NetSimulationWorld& getServer( NetSimulationHarness& self ) { return *test::ReflectedFieldRead::edit<unique_ptr<NetSimulationWorld>>( self, kServerField ); }

        static void collectClients( const NetSimulationHarness& self, vector<NetSimulationWorld*>& outListWorld )
        {
            outListWorld.clear();
            for ( const unique_ptr<NetSimulationWorld>& pWorld : test::ReflectedFieldRead::readReference<vector<unique_ptr<NetSimulationWorld>>>( self, kListClientField ) )
            {
                outListWorld.push_back( pWorld.get() );
            }
        }

        static bool isEveryClientConnected( const NetSimulationHarness& self )
        {
            for ( const unique_ptr<NetSimulationWorld>& pWorld : test::ReflectedFieldRead::readReference<vector<unique_ptr<NetSimulationWorld>>>( self, kListClientField ) )
            {
                if ( pWorld->isConnected() == false )
                    return false;
            }
            return true;
        }
        static void                setLinkConditions( NetSimulationHarness& self, int32 worldIndex, const NetSimulationLinkConditions& conditions ) { test::ReflectedMethod<void( int32, const NetSimulationLinkConditions& )>::call( self, kSetLinkConditions, worldIndex, conditions ); }
        static NetSimulationWorld* findClient( const NetSimulationHarness& self, int32 worldIndex ) { return test::ReflectedMethod<NetSimulationWorld*( int32 )>::call( self, kFindClient, worldIndex ); }
        static void                step( NetSimulationHarness& self ) { test::ReflectedMethod<void()>::call( self, kStep ); }
    };
} // namespace sw
