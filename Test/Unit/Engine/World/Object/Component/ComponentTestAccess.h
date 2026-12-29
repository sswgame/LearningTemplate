/**
 * @file ComponentTestAccess.h
 * @brief 테스트가 컴포넌트의 틱 장부를 직접 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 서브틱 등록 · 선행 조건 목록 · 틱 할 일 판정은 컴포넌트 자신과 틱 레지스트리만 쓰는 장부라 공개 API 에 없다(`Component.h`).
 *          그 함수들에 `FUNCTION( TestCallable )` 를 달아 개발 구성에서 이름으로 부른다(`test::ReflectedMethod`, friend 없음).
 *          여러 테스트 TU 가 함께 쓰므로 한 헤더에 둔다(TU 마다 따로 정의하면 같은 이름의 다른 정의가 된다).
 */
#pragma once
#include "Engine/World/Object/Component/Component.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ComponentTestAccess @brief 컴포넌트의 protected · private 틱 장부를 테스트에 엽니다(개발 메서드 호출). */
    struct ComponentTestAccess
    {
        static constexpr const utf8* kAddTickPrerequisite    = "addTickPrerequisite";
        static constexpr const utf8* kRemoveTickPrerequisite = "removeTickPrerequisite";
        static constexpr const utf8* kGetTickHandle          = "getTickHandle";

        static SubTickHandle registerSubTick( Component& comp, TickGroup group, uint32 subTickID, TickPhase phase, uint8 priority, Duration interval,
                                              SubTickThread thread = SubTickThread::AnyThread )
        {
            return test::ReflectedMethod<SubTickHandle( TickGroup, uint32, TickPhase, uint8, Duration, SubTickThread )>::call( comp, "registerSubTick", group, subTickID, phase, priority, interval,
                                                                                                                               thread );
        }
        static bool                               unregisterSubTick( Component& comp, uint32 subTickID ) { return test::ReflectedMethod<bool( uint32 )>::call( comp, "unregisterSubTick", subTickID ); }
        static const vector<SubTickPrerequisite>* findTickPrerequisites( const Component& comp, uint32 subTickID )
        {
            return test::ReflectedMethod<const vector<SubTickPrerequisite>*( uint32 )>::call( comp, "findTickPrerequisites", subTickID );
        }
        static bool          hasTickJobs( const Component& comp ) { return test::ReflectedMethod<bool()>::call( comp, "hasTickJobs" ); }
        static bool          addTickPrerequisite( Component& self, uint32 tickID, const SubTickHandle& prerequisiteHandle, TickPrerequisiteType type ) { return test::ReflectedMethod<bool( uint32, const SubTickHandle&, TickPrerequisiteType )>::call( self, kAddTickPrerequisite, tickID, prerequisiteHandle, type ); }
        static bool          removeTickPrerequisite( Component& self, uint32 tickID, const SubTickHandle& prerequisiteHandle ) { return test::ReflectedMethod<bool( uint32, const SubTickHandle& )>::call( self, kRemoveTickPrerequisite, tickID, prerequisiteHandle ); }
        static SubTickHandle getTickHandle( const Component& self ) { return test::ReflectedMethod<SubTickHandle()>::call( self, kGetTickHandle ); }
    };
} // namespace sw
