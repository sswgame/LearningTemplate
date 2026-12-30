/**
 * @file UIBindingConverter.h
 * @brief 바인딩 변환기(`{bind:필드, converter=Percent}`)의 등록 줄과 이름 → 함수 표입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/UI/Binding/UIBindingValue.h"

namespace sw
{
    /** @brief 변환기 함수입니다. @p in 을 바꿔 @p outValue 에 둡니다. 바꿀 수 없으면 false 를 반환하고 위젯 필드는 그대로 둡니다. */
    using UIBindingConvertFunction = bool ( * )( const UIBindingValue& in, UIBindingValue& outValue );

    /**
     * @struct UIBindingConverter
     * @brief 변환기 하나의 등록 줄입니다. 받는 종류, 내는 종류, 함수를 가집니다(종류는 바인딩을 연결할 때 타입 검사에 씁니다).
     * @details 변환 함수를 둔 .cpp 가 한 줄로 올린다(게임 · 키트도 같다). 엔진 변환기는 `UIBindingConverter.cpp` 에 있다.
     *          `SW_STATIC_REGISTRATION( uiBindingConverter, UIBindingConverter, UIBindingConverterAutoRegister, Invert, "Invert", &convertInvert, ReflectBuiltinType::Bool, ReflectBuiltinType::Bool );`
     */
    struct UIBindingConverter
    {
        static constexpr const utf8* kEntryType = "UI binding converter";

        string_view              _name{};
        UIBindingConvertFunction _pConvert{ nullptr };
        ReflectBuiltinType       _inputType{ ReflectBuiltinType::None };
        ReflectBuiltinType       _outputType{ ReflectBuiltinType::None };

        string_view getEntryName() const { return _name; }
        bool        isEntryValid() const { return _pConvert != nullptr; }
        /** @brief 등록 목록입니다. 이름은 대소문자를 보지 않는다. */
        SW_API static RegistrationList<const UIBindingConverter>& getEntries();
    };

    /**
     * @brief 이름 → 변환기 표입니다. 게임 스레드에서만 쓴다.
     * @details 바인딩은 변환기를 값으로 복사한다. 목록의 세대(`getList().getGeneration()`)가 바뀌면 다시 묶어야 한다(`UISubsystem::updateBindings`) — 그래서 변환기를 올린 모듈을 내려도 낡은 함수를 부르지 않는다.
     */
    using UIBindingConverterRegistry = NamedEntryRegistry<UIBindingConverter>;

    /** @brief 변환기의 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( UIBindingConverterAutoRegister, UIBindingConverter );
} // namespace sw
