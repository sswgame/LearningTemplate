/**
 * @file KeyboardDevice.h
 * @brief 표준 키보드 입력 장치입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Devices/InputButtonState.h"
#include "Engine/Platform/Input/IInputDevice.h"

namespace sw
{
    /**
     * @class KeyboardDevice
     * @brief 키보드 키 상태를 맡는 IInputDevice 구현입니다.
     * @details 글자 입력(WM_CHAR, X11 KeyPress 의 문자)은 키가 아니라 앱 수준 이벤트이므로 `InputSubsystem::registerTextInputCallback` 으로 받는다
     *          (언리얼의 `FSlateApplication::OnKeyChar` 에 해당한다).
     */
    class SW_API KeyboardDevice : public IInputDevice
    {
    public:
        KeyboardDevice();
        ~KeyboardDevice() override = default;

        KeyboardDevice( const KeyboardDevice& )            = delete;
        KeyboardDevice& operator=( const KeyboardDevice& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) IInputDevice 수명 주기
        // ------------------------------------------------------------------------------
        InputDeviceKind getDeviceKind() const override { return InputDeviceKind::Keyboard; }
        string_view     getDeviceName() const override { return "Keyboard"; }
        bool            isConnected() const override { return true; }

        void poll( float32 deltaTime ) override;
        void onFrameBegin( float32 deltaTime ) override;
        void onFrameEnd() override;
        void resetState() override;
        void hideFrameEdges() override;
        void restoreFrameEdges() override { _keys = _hiddenKeys; }

        bool isControlDown( uint16 controlIndex ) const override;
        bool wasControlPressed( uint16 controlIndex ) const override;
        bool wasControlReleased( uint16 controlIndex ) const override;

        // ------------------------------------------------------------------------------
        // 2) 키보드 전용 쿼리와 OS 이벤트 처리기
        // ------------------------------------------------------------------------------
        bool isKeyDown( Key key ) const;
        bool wasKeyPressed( Key key ) const;
        bool wasKeyReleased( Key key ) const;
        bool wasAnyKeyPressed() const { return _keys.wasAnyPressed(); }

        void setKeyDown( Key key, bool bDown ) { _keys.setDown( static_cast<size_t>( key ), bDown ); }

    private:
        static constexpr size_t kKeyCount = kEnumCount<Key>;

        InputButtonState<kKeyCount> _keys;       /**< Key 번호의 눌림 · 순간 비트입니다. 순간은 onFrameBegin/onFrameEnd 에서 지운다. */
        InputButtonState<kKeyCount> _hiddenKeys; /**< `hideFrameEdges` 가 따로 둔 값 */
    };
} // namespace sw
