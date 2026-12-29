/**
 * @file ScenePhysicsTestAccess.h
 * @brief 테스트가 물리 씬 서브시스템의 private 장부를 읽는 곳입니다(`PROPERTY( Transient )` 칸). 테스트(`Test/`)만 include 한다.
 * @details 접촉 유지 듣는 쪽 표와 열린 읽기 구간 수는 운영 코드가 묻지 않아 공개 API 에 없다. 두 테스트 TU 가 함께 쓰므로 한 헤더에 둔다(TU 마다 따로 정의하면 같은 이름의 다른 정의가 된다).
 */
#pragma once
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "ScenePhysicsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ScenePhysicsTestAccess @brief 물리 씬 서브시스템의 private 장부를 테스트에 엽니다. */
    struct ScenePhysicsTestAccess
    {
        static constexpr const utf8* kStayListenerField        = "_mapStayListener";
        static constexpr const utf8* kOpenReadScopeCountField ="_openReadScopeCount";

        /** @brief 오브젝트 @p objectID 에 걸린 접촉 유지 듣는 쪽의 수입니다. */
        static uint32 getContactStayListenerCount( const ScenePhysicsSubsystem& physics, uint64 objectID )
        {
            const auto& mapListener = test::ReflectedFieldRead::readReference<unordered_map<uint64, vector<ScenePhysicsSubsystem::ContactStayListenerEntry>>>( physics, kStayListenerField );
            const auto  found       = mapListener.find( objectID );
            return found != mapListener.end() ? static_cast<uint32>( found->second.size() ) : 0u;
        }
        /** @brief 지금 열려 있는 읽기 구간(`openReadScope`)의 수입니다. */
        static uint32 getOpenReadScopeCount( const ScenePhysicsSubsystem& physics ) { return test::ReflectedFieldRead::read<uint32>( physics, kOpenReadScopeCountField ); }
    };
} // namespace sw
