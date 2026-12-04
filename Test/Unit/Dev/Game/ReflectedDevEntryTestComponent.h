/**
 * @file ReflectedDevEntryTestComponent.h
 * @brief `ReflectedDevEntrySubsystem` 테스트의 컴포넌트입니다 — 감시 값 하나(`Test.ReflectedCount`)와 개발 명령 하나(`test.reflected.add`)를 반사 메타데이터로만 낸다.
 */
#pragma once
#include "Engine/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class ReflectedDevEntryTestComponent @brief 파일 머리말 참고. */
    REFLECT()
    class ReflectedDevEntryTestComponent final : public Component
    {
    public:
        REFLECT_BODY();

        FUNCTION( Watch = "Test.ReflectedCount", Tooltip = "Count of the reflected dev entry test component" )
        int32 getCount() const { return _count; }
        FUNCTION( DevCommand = "test.reflected.add", Tooltip = "Add to the count of the reflected dev entry test component" )
        void add( int32 amount, int32 times = 1 ) { _count += amount * times; }

    private:
        SW_TRANSIENT int32 _count{ 0 }; ///< 테스트가 읽는 값(저장하지 않는다)
    };
} // namespace sw
