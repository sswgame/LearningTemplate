/**
 * @file NetSimulationHarnessTestAccess.h
 * @brief 테스트가 `NetSimulationHarness` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Game/Base/Network/NetSimulationHarness.h"

#if defined( SW_SHIPPING )
    #error "NetSimulationHarnessTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NetSimulationHarnessTestAccess @brief `NetSimulationHarness` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSimulationHarnessTestAccess
    {
        static optional<uint32> stepUntil( NetSimulationHarness& self, bool ( *pPredicate )( const NetSimulationHarness&, void* ), void* pContext, uint32 maxTicks )
        {
            SW_ASSERT( pPredicate != nullptr );
            for ( uint32 index = 0; index <= maxTicks; ++index )
            {
                if ( pPredicate( self, pContext ) )
                    return index;
                if ( index < maxTicks )
                    self.step();
            }
            return nullopt;
        }
        static void                removeClient( NetSimulationHarness& self, int32 worldIndex ) { self.removeClient( worldIndex ); }
        static NetSimulationWorld& getServer( NetSimulationHarness& self ) { return *self._pServer; }

        static void collectClients( const NetSimulationHarness& self, vector<NetSimulationWorld*>& outListWorld )
        {
            outListWorld.clear();
            for ( const unique_ptr<NetSimulationWorld>& pWorld : self._listClient )
            {
                outListWorld.push_back( pWorld.get() );
            }
        }

        static bool isEveryClientConnected( const NetSimulationHarness& self )
        {
            for ( const unique_ptr<NetSimulationWorld>& pWorld : self._listClient )
            {
                if ( pWorld->isConnected() == false )
                    return false;
            }
            return true;
        }
        static void                setLinkConditions( NetSimulationHarness& self, int32 worldIndex, const NetSimulationLinkConditions& conditions ) { self.setLinkConditions( worldIndex, conditions ); }
        static NetSimulationWorld* findClient( const NetSimulationHarness& self, int32 worldIndex ) { return self.findClient( worldIndex ); }
        static void                step( NetSimulationHarness& self ) { self.step(); }
    };
} // namespace sw
