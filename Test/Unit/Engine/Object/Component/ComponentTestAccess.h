/**
 * @file ComponentTestAccess.h
 * @brief 테스트가 컴포넌트의 틱 장부를 직접 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 서브틱 등록 · 선행 조건 목록 · 틱 할 일 판정은 컴포넌트 자신과 틱 레지스트리만 쓰는 장부라 공개 API 에 없다(`Component.h`).
 *          여러 테스트 TU 가 함께 쓰므로 한 헤더에 둔다(TU 마다 따로 정의하면 같은 이름의 다른 정의가 된다).
 */
#pragma once
#include "Engine/Object/Component/Component.h"

#if defined( SW_SHIPPING )
    #error "ComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ComponentTestAccess @brief 컴포넌트의 protected · private 틱 장부를 테스트에 엽니다. */
    struct ComponentTestAccess
    {
        static SubTickHandle registerSubTick( Component& comp, TickGroup group, uint32 subTickID, TickPhase phase, uint8 priority, Duration interval )
        {
            return comp.registerSubTick( group, subTickID, phase, priority, interval );
        }
        static bool unregisterSubTick( Component& comp, uint32 subTickID ) { return comp.unregisterSubTick( subTickID ); }
        static const vector<SubTickPrerequisite>* findTickPrerequisites( const Component& comp, uint32 subTickID ) { return comp.findTickPrerequisites( subTickID ); }
        static bool hasTickJobs( const Component& comp ) { return comp.hasTickJobs(); }
    };
} // namespace sw
