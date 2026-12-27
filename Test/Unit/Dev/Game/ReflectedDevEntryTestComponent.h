/**
 * @file ReflectedDevEntryTestComponent.h
 * @brief `ReflectedDevEntrySubsystem` 테스트의 컴포넌트입니다. 감시 값 넷(필드 `Test.ReflectedCount` · 계산하는 함수 `Test.ReflectedLabelLength` · bool 을 돌려주는 `Test.ReflectedHasLabel` ·
 *        key 를 받아 optional 을 돌려주는 `Test.ReflectedLabelFind`)과 개발 명령 셋(`test.reflected.add` · 글 뷰 인자의 `test.reflected.label` · 실패 까닭을 싣는 `test.reflected.require`)을
 *        반사 메타데이터로만 낸다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class ReflectedDevEntryTestComponent @brief 파일 머리말 참고. */
    REFLECT()
    class ReflectedDevEntryTestComponent final : public Component
    {
    public:
        REFLECT_BODY();
        explicit ReflectedDevEntryTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        // 벽시계 칸(`Clock = Wall`)을 읽는지 보려고 단다 — 글 길이가 바깥 일을 따르는 것은 아니다.
        FUNCTION( Watch = "Test.ReflectedLabelLength", Clock = Wall, Tooltip = "Label length of the reflected dev entry test component" )
        uint32 getLabelLength() const { return static_cast<uint32>( _label.size() ); }
        FUNCTION( Watch = "Test.ReflectedHasLabel", Tooltip = "Whether the reflected dev entry test component has a label" )
        bool hasLabel() const { return _label.empty() == false; }
        FUNCTION( Watch = "Test.ReflectedLabelFind", Tooltip = "Position of the key text in the label of the reflected dev entry test component" )
        optional<uint32> findInLabel( string_view text ) const
        {
            const size_t position = string_view( _label ).find( text );
            if ( position == string_view::npos )
                return nullopt;
            return static_cast<uint32>( position );
        }
        FUNCTION( DevCommand = "test.reflected.require", Tooltip = "Fail with a reason while the reflected dev entry test component has no label" )
        expected<void> requireLabel() const
        {
            if ( _label.empty() )
                return unexpected( Error{ ErrorType::NotFound, "the label is empty" } );
            return {};
        }
        FUNCTION( DevCommand = "test.reflected.add", Tooltip = "Add to the count of the reflected dev entry test component" )
        void add( int32 amount, int32 times = 1 ) { _count += amount * times; }
        FUNCTION( DevCommand = "test.reflected.label", Tooltip = "Set the label of the reflected dev entry test component" )
        void setLabel( string_view label, string_view suffix = {} )
        {
            _label = label;
            _label += suffix;
        }

    private:
        PROPERTY( Transient, ReadOnly, Watch = "Test.ReflectedCount", Tooltip = "Count of the reflected dev entry test component" )
        int32               _count{ 0 }; ///< 테스트가 getter 없이 읽는 값(저장하지 않는다)
        PROPERTY( Transient )
        string _label;      ///< 글 뷰 인자 명령이 쓰는 값(저장하지 않는다)
    };
} // namespace sw
