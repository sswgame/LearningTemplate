#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Container/map.h"

#include "Engine/Platform/Input/Core/InputKeyTable.h"

#if defined( SW_PLATFORM_LINUX )
    #include "Core/Base/X11Headers.h"

    #include <linux/input-event-codes.h>

namespace sw
{
    namespace
    {
        /** @brief 레이아웃에 따라 키심이 달라지는 글자 · 숫자 · 구두점 키를 evdev 번호(자판의 물리 자리, 미국 배열 이름)로 읽습니다. 그 밖의 키는 `Key::Unknown` 입니다. */
        Key mapPhysicalKeyCode( uint32 evdevCode )
        {
            static const map<uint32, Key> s_mapEvdevKey{
                {         KEY_A,            Key::A},
                {         KEY_B,            Key::B},
                {         KEY_C,            Key::C},
                {         KEY_D,            Key::D},
                {         KEY_E,            Key::E},
                {         KEY_F,            Key::F},
                {         KEY_G,            Key::G},
                {         KEY_H,            Key::H},
                {         KEY_I,            Key::I},
                {         KEY_J,            Key::J},
                {         KEY_K,            Key::K},
                {         KEY_L,            Key::L},
                {         KEY_M,            Key::M},
                {         KEY_N,            Key::N},
                {         KEY_O,            Key::O},
                {         KEY_P,            Key::P},
                {         KEY_Q,            Key::Q},
                {         KEY_R,            Key::R},
                {         KEY_S,            Key::S},
                {         KEY_T,            Key::T},
                {         KEY_U,            Key::U},
                {         KEY_V,            Key::V},
                {         KEY_W,            Key::W},
                {         KEY_X,            Key::X},
                {         KEY_Y,            Key::Y},
                {         KEY_Z,            Key::Z},
                {         KEY_0,       Key::Digit0},
                {         KEY_1,       Key::Digit1},
                {         KEY_2,       Key::Digit2},
                {         KEY_3,       Key::Digit3},
                {         KEY_4,       Key::Digit4},
                {         KEY_5,       Key::Digit5},
                {         KEY_6,       Key::Digit6},
                {         KEY_7,       Key::Digit7},
                {         KEY_8,       Key::Digit8},
                {         KEY_9,       Key::Digit9},
                {     KEY_MINUS,        Key::Minus},
                {     KEY_EQUAL,        Key::Equal},
                { KEY_LEFTBRACE,  Key::LeftBracket},
                {KEY_RIGHTBRACE, Key::RightBracket},
                { KEY_BACKSLASH,    Key::Backslash},
                { KEY_SEMICOLON,    Key::Semicolon},
                {KEY_APOSTROPHE,   Key::Apostrophe},
                {     KEY_GRAVE,        Key::Grave},
                {     KEY_COMMA,        Key::Comma},
                {       KEY_DOT,       Key::Period},
                {     KEY_SLASH,        Key::Slash},
            };
            const auto iter = s_mapEvdevKey.find( evdevCode );
            return iter != s_mapEvdevKey.end() ? iter->second : Key::Unknown;
        }
    } // namespace

    Key InputKeyTable::mapX11Key( uint64 keySym, uint32 keyCode )
    {
        const Key key = mapX11KeySym( keySym );
        if ( key != Key::Unknown )
            return key;
        // X 키 코드 · xkb 키 코드는 evdev 번호 + 8 이다(xkbcommon 규약, evdev 규칙을 쓰는 X 서버 전부).
        constexpr uint32 kEvdevOffset = 8;
        return keyCode >= kEvdevOffset ? mapPhysicalKeyCode( keyCode - kEvdevOffset ) : Key::Unknown;
    }

    // X11 KeySym 에서 Key 로 가는 switch 표이고 케이스마다 한 줄이라 나누지 않는다.
    Key InputKeyTable::mapX11KeySym( uint64 keySym )
    {
        // 글자 · 숫자 · F 키는 KeySym 과 Key 가 같은 차례라 범위로 계산한다(Win32 표와 같은 꼴).
        if ( XK_a <= keySym && keySym <= XK_z )
            return static_cast<Key>( static_cast<uint8>( Key::A ) + static_cast<uint8>( keySym - XK_a ) );
        if ( XK_A <= keySym && keySym <= XK_Z )
            return static_cast<Key>( static_cast<uint8>( Key::A ) + static_cast<uint8>( keySym - XK_A ) );
        if ( XK_0 <= keySym && keySym <= XK_9 )
            return static_cast<Key>( static_cast<uint8>( Key::Digit0 ) + static_cast<uint8>( keySym - XK_0 ) );
        if ( XK_F1 <= keySym && keySym <= XK_F12 )
            return static_cast<Key>( static_cast<uint8>( Key::F1 ) + static_cast<uint8>( keySym - XK_F1 ) );
        static const map<uint64, Key> s_mapKeySymKey{
            {          XK_Escape,         Key::Escape},
            {             XK_Tab,            Key::Tab},
            {    XK_ISO_Left_Tab,            Key::Tab},
            {       XK_Caps_Lock,       Key::CapsLock},
            {          XK_Return,          Key::Enter},
            {           XK_space,          Key::Space},
            {       XK_BackSpace,      Key::Backspace},
            {          XK_Insert,         Key::Insert},
            {          XK_Delete,         Key::Delete},
            {            XK_Home,           Key::Home},
            {             XK_End,            Key::End},
            {         XK_Page_Up,         Key::PageUp},
            {       XK_Page_Down,       Key::PageDown},
            {            XK_Left,           Key::Left},
            {           XK_Right,          Key::Right},
            {              XK_Up,             Key::Up},
            {            XK_Down,           Key::Down},
            {           XK_Print,    Key::PrintScreen},
            {     XK_Scroll_Lock,     Key::ScrollLock},
            {           XK_Pause,          Key::Pause},
            {         XK_Shift_L,      Key::LeftShift},
            {         XK_Shift_R,     Key::RightShift},
            {       XK_Control_L,    Key::LeftControl},
            {       XK_Control_R,   Key::RightControl},
            {           XK_Alt_L,        Key::LeftAlt},
            {          XK_Meta_L,        Key::LeftAlt},
            {           XK_Alt_R,       Key::RightAlt},
            {          XK_Meta_R,       Key::RightAlt},
            {XK_ISO_Level3_Shift,       Key::RightAlt},
            {         XK_Super_L,      Key::LeftSuper},
            {         XK_Super_R,     Key::RightSuper},
            {            XK_Menu,           Key::Menu},
            {           XK_minus,          Key::Minus},
            {           XK_equal,          Key::Equal},
            {     XK_bracketleft,    Key::LeftBracket},
            {    XK_bracketright,   Key::RightBracket},
            {       XK_backslash,      Key::Backslash},
            {       XK_semicolon,      Key::Semicolon},
            {      XK_apostrophe,     Key::Apostrophe},
            {           XK_grave,          Key::Grave},
            {           XK_comma,          Key::Comma},
            {          XK_period,         Key::Period},
            {           XK_slash,          Key::Slash},
            {        XK_Num_Lock,        Key::NumLock},
            // 숫자 패드 키의 0 번 칸은 NumLock 이 꺼진 쪽(XK_KP_Home …)이고, 숫자는 NumLock 칸이다. 키 이름은 두 칸 모두 같은 물리 키다(Win32 의 VK_NUMPAD 와 스캔코드처럼).
            {            XK_KP_0,        Key::Numpad0},
            {       XK_KP_Insert,        Key::Numpad0},
            {            XK_KP_1,        Key::Numpad1},
            {          XK_KP_End,        Key::Numpad1},
            {            XK_KP_2,        Key::Numpad2},
            {         XK_KP_Down,        Key::Numpad2},
            {            XK_KP_3,        Key::Numpad3},
            {    XK_KP_Page_Down,        Key::Numpad3},
            {            XK_KP_4,        Key::Numpad4},
            {         XK_KP_Left,        Key::Numpad4},
            {            XK_KP_5,        Key::Numpad5},
            {        XK_KP_Begin,        Key::Numpad5},
            {            XK_KP_6,        Key::Numpad6},
            {        XK_KP_Right,        Key::Numpad6},
            {            XK_KP_7,        Key::Numpad7},
            {         XK_KP_Home,        Key::Numpad7},
            {            XK_KP_8,        Key::Numpad8},
            {           XK_KP_Up,        Key::Numpad8},
            {            XK_KP_9,        Key::Numpad9},
            {      XK_KP_Page_Up,        Key::Numpad9},
            {       XK_KP_Divide,   Key::NumpadDivide},
            {     XK_KP_Multiply, Key::NumpadMultiply},
            {     XK_KP_Subtract, Key::NumpadSubtract},
            {          XK_KP_Add,      Key::NumpadAdd},
            {      XK_KP_Decimal,  Key::NumpadDecimal},
            {    XK_KP_Separator,  Key::NumpadDecimal},
            {       XK_KP_Delete,  Key::NumpadDecimal},
            {        XK_KP_Enter,    Key::NumpadEnter},
        };
        const auto iter = s_mapKeySymKey.find( keySym );
        return iter != s_mapKeySymKey.end() ? iter->second : Key::Unknown;
    }
} // namespace sw
#endif
