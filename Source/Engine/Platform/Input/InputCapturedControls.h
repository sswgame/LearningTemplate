/**
 * @file InputCapturedControls.h
 * @brief 게임이 아닌 쪽이 쥔 동안 눌려 게임에 가리는 키와 패드 컨트롤을 적는 `InputCapturedControls` 를 선언합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"

namespace sw
{
    class InputSubsystem;

    /**
     * @class InputCapturedControls
     * @brief 가린 키와 패드 컨트롤입니다. 뗄 때까지 가린 채로 두고, 뗀 다음 프레임에 풉니다.
     * @details 콘솔을 닫은 Esc · B 가 게임의 입력으로 새지 않게 한다. 뗀 프레임에도 가린다 — 게임이 누른 적 없는 컨트롤의 "뗌" 을 보지 않게.
     */
    class SW_API InputCapturedControls
    {
    public:
        InputCapturedControls();

        /** @brief 키 하나가 눌렸습니다. 게임이 키보드를 쥐었으면 가림을 풀고, 아니면 가립니다. */
        void trackKeyPress( Key key, bool bGameOwnsKeyboard );
        /** @brief @p input 의 패드마다 지금 눌려 있는 컨트롤(버튼과 두 트리거)을 가립니다. */
        void captureHeldGamepadControls( const InputSubsystem& input );
        /** @brief 이미 뗀 키의 가림을 풉니다(프레임 시작, 이벤트 적용 전). */
        void releaseKeys( const InputSubsystem& input );
        /** @brief 이미 뗀 패드 컨트롤의 가림을 풉니다(프레임 시작, 폴링 전). 없어진 패드는 가릴 것이 없다. */
        void releaseGamepadControls( const InputSubsystem& input );
        /** @brief 가림을 모두 풉니다. */
        void clear();

        bool isKeyCaptured( Key key ) const;
        bool isGamepadControlCaptured( uint32 padIndex, uint16 controlIndex ) const;

    private:
        static constexpr size_t kKeyMaskWordBits  = 64; ///< 키 마스크의 낱말 하나가 싣는 키 수
        static constexpr size_t kKeyMaskWordCount = ( kEnumCount<Key> + kKeyMaskWordBits - 1 ) / kKeyMaskWordBits;

    private:
        uint64 _arrKeyMask[kKeyMaskWordCount];
        uint32 _arrGamepadMask[kMaxGamepadSlot]; ///< 비트는 버튼의 열거자 번호, 트리거는 버튼 뒤 두 비트
    };
} // namespace sw
