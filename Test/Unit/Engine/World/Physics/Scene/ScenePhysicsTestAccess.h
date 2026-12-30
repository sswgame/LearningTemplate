/**
 * @file ScenePhysicsTestAccess.h
 * @brief 물리 씬 서브시스템의 장부를 테스트가 셀 때 쓰는 도우미입니다. 테스트(`Test/`)만 include 한다.
 * @details 두 테스트 TU 가 함께 쓰므로 한 헤더에 둔다(TU 마다 따로 정의하면 같은 이름의 다른 정의가 된다).
 */
#pragma once
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#if defined( SW_SHIPPING )
    #error "ScenePhysicsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ScenePhysicsTestAccess @brief 물리 씬 서브시스템의 장부를 셉니다. */
    struct ScenePhysicsTestAccess
    {
        /** @brief 오브젝트 @p objectID 에 걸린 접촉 유지 듣는 쪽의 수입니다. */
        static uint32 getContactStayListenerCount( const ScenePhysicsSubsystem& physics, uint64 objectID )
        {
            const PhysicsContactEvents::StayListenerMap& mapListener = physics.getContacts().getStayListeners();
            const auto                                   found       = mapListener.find( objectID );
            return found != mapListener.end() ? static_cast<uint32>( found->second.size() ) : 0u;
        }
    };
} // namespace sw
