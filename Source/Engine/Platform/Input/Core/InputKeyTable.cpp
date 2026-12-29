#include "pch.h"

#include "Engine/Platform/Input/Core/InputKeyTable.h"

#include "Core/Container/map.h"

#include "Engine/Platform/Input/Core/AndroidKeyCode.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    // 스캔 코드에서 Key 로 가는 정렬 표(확장 여부별)다. 줄마다 한 키라 나누지 않는다.
    Key InputKeyTable::mapScanCodeToKey( uint32 scanCode, bool bExtended )
    {
        if ( bExtended )
        {
            static const map<uint32, Key> s_mapExtendedScanCodeKey{
                {0x1C,  Key::NumpadEnter},
                {0x1D, Key::RightControl},
                {0x38,     Key::RightAlt},
                {0x47,         Key::Home},
                {0x48,           Key::Up},
                {0x49,       Key::PageUp},
                {0x4B,         Key::Left},
                {0x4D,        Key::Right},
                {0x4F,          Key::End},
                {0x50,         Key::Down},
                {0x51,     Key::PageDown},
                {0x52,       Key::Insert},
                {0x53,       Key::Delete},
                {0x5B,    Key::LeftSuper},
                {0x5C,   Key::RightSuper},
            };
            const auto iterExtended = s_mapExtendedScanCodeKey.find( scanCode );
            if ( iterExtended != s_mapExtendedScanCodeKey.end() )
                return iterExtended->second;
        }

        static const map<uint32, Key> s_mapScanCodeKey{
            {0x01,      Key::Escape},
            {0x02,      Key::Digit1},
            {0x03,      Key::Digit2},
            {0x04,      Key::Digit3},
            {0x05,      Key::Digit4},
            {0x06,      Key::Digit5},
            {0x07,      Key::Digit6},
            {0x08,      Key::Digit7},
            {0x09,      Key::Digit8},
            {0x0A,      Key::Digit9},
            {0x0B,      Key::Digit0},
            {0x0E,   Key::Backspace},
            {0x0F,         Key::Tab},
            {0x10,           Key::Q},
            {0x11,           Key::W},
            {0x12,           Key::E},
            {0x13,           Key::R},
            {0x14,           Key::T},
            {0x15,           Key::Y},
            {0x16,           Key::U},
            {0x17,           Key::I},
            {0x18,           Key::O},
            {0x19,           Key::P},
            {0x1C,       Key::Enter},
            {0x1D, Key::LeftControl},
            {0x1E,           Key::A},
            {0x1F,           Key::S},
            {0x20,           Key::D},
            {0x21,           Key::F},
            {0x22,           Key::G},
            {0x23,           Key::H},
            {0x24,           Key::J},
            {0x25,           Key::K},
            {0x26,           Key::L},
            {0x2A,   Key::LeftShift},
            {0x2C,           Key::Z},
            {0x2D,           Key::X},
            {0x2E,           Key::C},
            {0x2F,           Key::V},
            {0x30,           Key::B},
            {0x31,           Key::N},
            {0x32,           Key::M},
            {0x36,  Key::RightShift},
            {0x38,     Key::LeftAlt},
            {0x39,       Key::Space},
            {0x3A,    Key::CapsLock},
            {0x3B,          Key::F1},
            {0x3C,          Key::F2},
            {0x3D,          Key::F3},
            {0x3E,          Key::F4},
            {0x3F,          Key::F5},
            {0x40,          Key::F6},
            {0x41,          Key::F7},
            {0x42,          Key::F8},
            {0x43,          Key::F9},
            {0x44,         Key::F10},
            {0x57,         Key::F11},
            {0x58,         Key::F12},
        };
        const auto iter = s_mapScanCodeKey.find( scanCode );
        return iter != s_mapScanCodeKey.end() ? iter->second : Key::Unknown;
    }

    Key InputKeyTable::mapAndroidKeyCode( int32 keyCode )
    {
        const auto isInRange = [keyCode]( int32 first, int32 last )
        { return first <= keyCode && keyCode <= last; };
        const auto offsetKey = [keyCode]( Key firstKey, int32 firstCode )
        { return static_cast<Key>( static_cast<uint32>( firstKey ) + static_cast<uint32>( keyCode - firstCode ) ); };
        if ( isInRange( AndroidKeyCode::kA, AndroidKeyCode::kZ ) )
            return offsetKey( Key::A, AndroidKeyCode::kA );
        if ( isInRange( AndroidKeyCode::kDigit0, AndroidKeyCode::kDigit9 ) )
            return offsetKey( Key::Digit0, AndroidKeyCode::kDigit0 );
        if ( isInRange( AndroidKeyCode::kF1, AndroidKeyCode::kF12 ) )
            return offsetKey( Key::F1, AndroidKeyCode::kF1 );
        if ( isInRange( AndroidKeyCode::kNumpad0, AndroidKeyCode::kNumpad9 ) )
            return offsetKey( Key::Numpad0, AndroidKeyCode::kNumpad0 );
        struct CodeKey
        {
            int32 _code;
            Key   _key;
        };
        // 뒤로 가기(Back)는 Escape 다 — 일시 정지 메뉴 · 화면 닫기가 같은 액션을 받는다(언리얼 Android 의 Back → Escape 와 같다, 기억).
        static constexpr CodeKey kArrCode[] = {
            {      AndroidKeyCode::kBack,       Key::Escape},
            {    AndroidKeyCode::kEscape,       Key::Escape},
            {       AndroidKeyCode::kTab,          Key::Tab},
            {     AndroidKeyCode::kEnter,        Key::Enter},
            {     AndroidKeyCode::kSpace,        Key::Space},
            {       AndroidKeyCode::kDel,    Key::Backspace},
            {AndroidKeyCode::kForwardDel,       Key::Delete},
            {  AndroidKeyCode::kDPadLeft,         Key::Left},
            { AndroidKeyCode::kDPadRight,        Key::Right},
            {    AndroidKeyCode::kDPadUp,           Key::Up},
            {  AndroidKeyCode::kDPadDown,         Key::Down},
            { AndroidKeyCode::kShiftLeft,    Key::LeftShift},
            {AndroidKeyCode::kShiftRight,   Key::RightShift},
            {  AndroidKeyCode::kCtrlLeft,  Key::LeftControl},
            { AndroidKeyCode::kCtrlRight, Key::RightControl},
            {   AndroidKeyCode::kAltLeft,      Key::LeftAlt},
            {  AndroidKeyCode::kAltRight,     Key::RightAlt},
            {     AndroidKeyCode::kMinus,        Key::Minus},
            {    AndroidKeyCode::kEquals,        Key::Equal},
            {     AndroidKeyCode::kComma,        Key::Comma},
            {    AndroidKeyCode::kPeriod,       Key::Period},
            {     AndroidKeyCode::kSlash,        Key::Slash},
        };
        for ( const CodeKey& entry : kArrCode )
        {
            if ( entry._code == keyCode )
                return entry._key;
        }
        return Key::Unknown;
    }

    optional<GamepadButton> InputKeyTable::mapAndroidGamepadKeyCode( int32 keyCode )
    {
        struct CodeButton
        {
            int32         _code;
            GamepadButton _button;
        };
        static constexpr CodeButton kArrCode[] = {
            {     AndroidKeyCode::kButtonA,             GamepadButton::A},
            {     AndroidKeyCode::kButtonB,             GamepadButton::B},
            {     AndroidKeyCode::kButtonX,             GamepadButton::X},
            {     AndroidKeyCode::kButtonY,             GamepadButton::Y},
            {    AndroidKeyCode::kButtonL1,  GamepadButton::LeftShoulder},
            {    AndroidKeyCode::kButtonR1, GamepadButton::RightShoulder},
            {AndroidKeyCode::kButtonThumbL,     GamepadButton::LeftThumb},
            {AndroidKeyCode::kButtonThumbR,    GamepadButton::RightThumb},
            { AndroidKeyCode::kButtonStart,         GamepadButton::Start},
            {AndroidKeyCode::kButtonSelect,          GamepadButton::Back},
            {      AndroidKeyCode::kDPadUp,        GamepadButton::DPadUp},
            {    AndroidKeyCode::kDPadDown,      GamepadButton::DPadDown},
            {    AndroidKeyCode::kDPadLeft,      GamepadButton::DPadLeft},
            {   AndroidKeyCode::kDPadRight,     GamepadButton::DPadRight},
        };
        for ( const CodeButton& entry : kArrCode )
        {
            if ( entry._code == keyCode )
                return entry._button;
        }
        return nullopt;
    }

    Key InputKeyTable::mapWebKeyCode( string_view domCode )
    {
        struct CodeName
        {
            const utf8* _pDomCode;
            const utf8* _pKeyName;
        };
        static constexpr CodeName kArrCodeName[] = {
            {   "ArrowLeft",         "Left"},
            {  "ArrowRight",        "Right"},
            {     "ArrowUp",           "Up"},
            {   "ArrowDown",         "Down"},
            {   "ShiftLeft",    "LeftShift"},
            {  "ShiftRight",   "RightShift"},
            { "ControlLeft",  "LeftControl"},
            {"ControlRight", "RightControl"},
            {     "AltLeft",      "LeftAlt"},
            {    "AltRight",     "RightAlt"},
            {    "MetaLeft",    "LeftSuper"},
            {   "MetaRight",   "RightSuper"},
            { "ContextMenu",         "Menu"},
            { "BracketLeft",  "LeftBracket"},
            {"BracketRight", "RightBracket"},
            {       "Quote",   "Apostrophe"},
            {   "Backquote",        "Grave"},
        };
        if ( domCode.empty() )
            return Key::Unknown;
        for ( const CodeName& entry : kArrCodeName )
        {
            if ( domCode == entry._pDomCode )
                return findKeyByName( entry._pKeyName );
        }
        constexpr string_view kLetterPrefix = "Key"; // "KeyA" → "A"
        if ( domCode.size() == kLetterPrefix.size() + 1 && domCode.substr( 0, kLetterPrefix.size() ) == kLetterPrefix )
            return findKeyByName( domCode.substr( kLetterPrefix.size() ) );
        return findKeyByName( domCode );
    }

    Key InputKeyTable::findKeyByName( const string_view name )
    {
        return EnumNameCache::tryParseEnum<Key>( name ).value_or( Key::Unknown );
    }

    optional<MouseButton> InputKeyTable::findMouseButtonByName( const string_view name )
    {
        return EnumNameCache::tryParseEnum<MouseButton>( name );
    }

    optional<GamepadButton> InputKeyTable::findGamepadButtonByName( const string_view name )
    {
        return EnumNameCache::tryParseEnum<GamepadButton>( name );
    }
} // namespace sw
