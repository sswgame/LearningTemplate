#include "pch.h"

#include "Core/Algorithm/MapUtil.h"
#include "Core/Container/map.h"
#include "Core/Foundation/PlatformOSHeaders.h"

#include "Engine/Input/Map/InputKeyTable.h"

namespace sw
{
    namespace
    {
        struct InputKeyTableWin32Internal
        {
            static constexpr uint32 kExtendedKeyFlag = 0x01000000u;                  ///< lParam 24 번 비트입니다. 오른쪽 Ctrl, Alt, 숫자패드 Enter 에 켜집니다.
            static constexpr SHORT  kKeyDownBit      = static_cast<SHORT>( 0x8000 ); ///< GetAsyncKeyState 의 지금 눌림 비트입니다.

            static Key resolveShiftKey( intptr_t lParam )
            {
                if ( lParam != 0 )
                {
                    const uint32 scancode = ( static_cast<uint32>( lParam ) & 0x00FF0000 ) >> 16;
                    const uint32 mappedVk = MapVirtualKeyW( scancode, MAPVK_VSC_TO_VK_EX );
                    if ( mappedVk == VK_RSHIFT )
                        return Key::RightShift;
                    if ( mappedVk == VK_LSHIFT )
                        return Key::LeftShift;
                }

                const bool left  = ( GetAsyncKeyState( VK_LSHIFT ) & kKeyDownBit ) != 0;
                const bool right = ( GetAsyncKeyState( VK_RSHIFT ) & kKeyDownBit ) != 0;
                if ( right && left == false )
                    return Key::RightShift;
                return Key::LeftShift;
            }

            static Key resolveControlKey( intptr_t lParam )
            {
                if ( lParam != 0 )
                {
                    if ( ( static_cast<uint32>( lParam ) & kExtendedKeyFlag ) != 0 )
                        return Key::RightControl;
                    return Key::LeftControl;
                }

                const bool left  = ( GetAsyncKeyState( VK_LCONTROL ) & kKeyDownBit ) != 0;
                const bool right = ( GetAsyncKeyState( VK_RCONTROL ) & kKeyDownBit ) != 0;
                if ( right && left == false )
                    return Key::RightControl;
                return Key::LeftControl;
            }

            static Key resolveAltKey( intptr_t lParam )
            {
                if ( lParam != 0 )
                {
                    if ( ( static_cast<uint32>( lParam ) & kExtendedKeyFlag ) != 0 )
                        return Key::RightAlt;
                    return Key::LeftAlt;
                }

                const bool left  = ( GetAsyncKeyState( VK_LMENU ) & kKeyDownBit ) != 0;
                const bool right = ( GetAsyncKeyState( VK_RMENU ) & kKeyDownBit ) != 0;
                if ( right && left == false )
                    return Key::RightAlt;
                return Key::LeftAlt;
            }

            inline static const InputKeyTable::VkKeyPair kArrPollKeys[] = {
                {          'A',              Key::A},
                {          'B',              Key::B},
                {          'C',              Key::C},
                {          'D',              Key::D},
                {          'E',              Key::E},
                {          'F',              Key::F},
                {          'G',              Key::G},
                {          'H',              Key::H},
                {          'I',              Key::I},
                {          'J',              Key::J},
                {          'K',              Key::K},
                {          'L',              Key::L},
                {          'M',              Key::M},
                {          'N',              Key::N},
                {          'O',              Key::O},
                {          'P',              Key::P},
                {          'Q',              Key::Q},
                {          'R',              Key::R},
                {          'S',              Key::S},
                {          'T',              Key::T},
                {          'U',              Key::U},
                {          'V',              Key::V},
                {          'W',              Key::W},
                {          'X',              Key::X},
                {          'Y',              Key::Y},
                {          'Z',              Key::Z},

                {          '0',         Key::Digit0},
                {          '1',         Key::Digit1},
                {          '2',         Key::Digit2},
                {          '3',         Key::Digit3},
                {          '4',         Key::Digit4},
                {          '5',         Key::Digit5},
                {          '6',         Key::Digit6},
                {          '7',         Key::Digit7},
                {          '8',         Key::Digit8},
                {          '9',         Key::Digit9},

                {        VK_F1,             Key::F1},
                {        VK_F2,             Key::F2},
                {        VK_F3,             Key::F3},
                {        VK_F4,             Key::F4},
                {        VK_F5,             Key::F5},
                {        VK_F6,             Key::F6},
                {        VK_F7,             Key::F7},
                {        VK_F8,             Key::F8},
                {        VK_F9,             Key::F9},
                {       VK_F10,            Key::F10},
                {       VK_F11,            Key::F11},
                {       VK_F12,            Key::F12},

                {    VK_ESCAPE,         Key::Escape},
                {       VK_TAB,            Key::Tab},
                {   VK_CAPITAL,       Key::CapsLock},
                {    VK_RETURN,          Key::Enter},
                {     VK_SPACE,          Key::Space},
                {      VK_BACK,      Key::Backspace},
                {    VK_INSERT,         Key::Insert},
                {    VK_DELETE,         Key::Delete},
                {      VK_HOME,           Key::Home},
                {       VK_END,            Key::End},
                {     VK_PRIOR,         Key::PageUp},
                {      VK_NEXT,       Key::PageDown},
                {      VK_LEFT,           Key::Left},
                {     VK_RIGHT,          Key::Right},
                {        VK_UP,             Key::Up},
                {      VK_DOWN,           Key::Down},
                {  VK_SNAPSHOT,    Key::PrintScreen},
                {    VK_SCROLL,     Key::ScrollLock},
                {     VK_PAUSE,          Key::Pause},

                {    VK_LSHIFT,      Key::LeftShift},
                {    VK_RSHIFT,     Key::RightShift},
                {  VK_LCONTROL,    Key::LeftControl},
                {  VK_RCONTROL,   Key::RightControl},
                {     VK_LMENU,        Key::LeftAlt},
                {     VK_RMENU,       Key::RightAlt},
                {      VK_LWIN,      Key::LeftSuper},
                {      VK_RWIN,     Key::RightSuper},
                {      VK_APPS,           Key::Menu},

                { VK_OEM_MINUS,          Key::Minus},
                {  VK_OEM_PLUS,          Key::Equal},
                {     VK_OEM_4,    Key::LeftBracket},
                {     VK_OEM_6,   Key::RightBracket},
                {     VK_OEM_5,      Key::Backslash},
                {     VK_OEM_1,      Key::Semicolon},
                {     VK_OEM_7,     Key::Apostrophe},
                {     VK_OEM_3,          Key::Grave},
                { VK_OEM_COMMA,          Key::Comma},
                {VK_OEM_PERIOD,         Key::Period},
                {     VK_OEM_2,          Key::Slash},

                {   VK_NUMLOCK,        Key::NumLock},
                {   VK_NUMPAD0,        Key::Numpad0},
                {   VK_NUMPAD1,        Key::Numpad1},
                {   VK_NUMPAD2,        Key::Numpad2},
                {   VK_NUMPAD3,        Key::Numpad3},
                {   VK_NUMPAD4,        Key::Numpad4},
                {   VK_NUMPAD5,        Key::Numpad5},
                {   VK_NUMPAD6,        Key::Numpad6},
                {   VK_NUMPAD7,        Key::Numpad7},
                {   VK_NUMPAD8,        Key::Numpad8},
                {   VK_NUMPAD9,        Key::Numpad9},
                {    VK_DIVIDE,   Key::NumpadDivide},
                {  VK_MULTIPLY, Key::NumpadMultiply},
                {  VK_SUBTRACT, Key::NumpadSubtract},
                {       VK_ADD,      Key::NumpadAdd},
                {   VK_DECIMAL,  Key::NumpadDecimal},
                // 숫자 패드 Enter 는 VK_RETURN 을 같이 쓴다. 폴링으로는 구분할 수 없으므로 Key::Enter 에 맡긴다.
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    // 가상 키 코드에서 Key 로 가는 switch 표이고 케이스마다 한 줄이라 나누지 않는다.
    Key InputKeyTable::mapWin32VirtualKey( uintptr_t vk, intptr_t lParam )
    {
        if ( 'A' <= vk && vk <= 'Z' )
            return static_cast<Key>( static_cast<uint8>( Key::A ) + static_cast<uint8>( vk - 'A' ) );
        if ( 'a' <= vk && vk <= 'z' )
            return static_cast<Key>( static_cast<uint8>( Key::A ) + static_cast<uint8>( vk - 'a' ) );
        if ( '0' <= vk && vk <= '9' )
            return static_cast<Key>( static_cast<uint8>( Key::Digit0 ) + static_cast<uint8>( vk - '0' ) );
        // 왼쪽 · 오른쪽을 lParam(확장 비트 · 스캔 코드)으로 가르는 키는 표 밖에서 고른다.
        if ( vk == VK_RETURN )
            return ( static_cast<uint32>( lParam ) & InputKeyTableWin32Internal::kExtendedKeyFlag ) != 0 ? Key::NumpadEnter : Key::Enter;
        if ( vk == VK_SHIFT )
            return InputKeyTableWin32Internal::resolveShiftKey( lParam );
        if ( vk == VK_CONTROL )
            return InputKeyTableWin32Internal::resolveControlKey( lParam );
        if ( vk == VK_MENU )
            return InputKeyTableWin32Internal::resolveAltKey( lParam );

        static const map<uintptr_t, Key> s_mapVirtualKey = MapUtil::makeUniqueKeyMap<map<uintptr_t, Key>>( {
            {        VK_F1,             Key::F1},
            {        VK_F2,             Key::F2},
            {        VK_F3,             Key::F3},
            {        VK_F4,             Key::F4},
            {        VK_F5,             Key::F5},
            {        VK_F6,             Key::F6},
            {        VK_F7,             Key::F7},
            {        VK_F8,             Key::F8},
            {        VK_F9,             Key::F9},
            {       VK_F10,            Key::F10},
            {       VK_F11,            Key::F11},
            {       VK_F12,            Key::F12},
            {    VK_ESCAPE,         Key::Escape},
            {       VK_TAB,            Key::Tab},
            {   VK_CAPITAL,       Key::CapsLock},
            {     VK_SPACE,          Key::Space},
            {      VK_BACK,      Key::Backspace},
            {    VK_INSERT,         Key::Insert},
            {    VK_DELETE,         Key::Delete},
            {      VK_HOME,           Key::Home},
            {       VK_END,            Key::End},
            {     VK_PRIOR,         Key::PageUp},
            {      VK_NEXT,       Key::PageDown},
            {      VK_LEFT,           Key::Left},
            {     VK_RIGHT,          Key::Right},
            {        VK_UP,             Key::Up},
            {      VK_DOWN,           Key::Down},
            {  VK_SNAPSHOT,    Key::PrintScreen},
            {    VK_SCROLL,     Key::ScrollLock},
            {     VK_PAUSE,          Key::Pause},
            {    VK_LSHIFT,      Key::LeftShift},
            {    VK_RSHIFT,     Key::RightShift},
            {  VK_LCONTROL,    Key::LeftControl},
            {  VK_RCONTROL,   Key::RightControl},
            {     VK_LMENU,        Key::LeftAlt},
            {     VK_RMENU,       Key::RightAlt},
            {      VK_LWIN,      Key::LeftSuper},
            {      VK_RWIN,     Key::RightSuper},
            {      VK_APPS,           Key::Menu},
            { VK_OEM_MINUS,          Key::Minus},
            {  VK_OEM_PLUS,          Key::Equal},
            {     VK_OEM_4,    Key::LeftBracket},
            {     VK_OEM_6,   Key::RightBracket},
            {     VK_OEM_5,      Key::Backslash},
            {     VK_OEM_1,      Key::Semicolon},
            {     VK_OEM_7,     Key::Apostrophe},
            {     VK_OEM_3,          Key::Grave},
            { VK_OEM_COMMA,          Key::Comma},
            {VK_OEM_PERIOD,         Key::Period},
            {     VK_OEM_2,          Key::Slash},
            {   VK_NUMLOCK,        Key::NumLock},
            {   VK_NUMPAD0,        Key::Numpad0},
            {   VK_NUMPAD1,        Key::Numpad1},
            {   VK_NUMPAD2,        Key::Numpad2},
            {   VK_NUMPAD3,        Key::Numpad3},
            {   VK_NUMPAD4,        Key::Numpad4},
            {   VK_NUMPAD5,        Key::Numpad5},
            {   VK_NUMPAD6,        Key::Numpad6},
            {   VK_NUMPAD7,        Key::Numpad7},
            {   VK_NUMPAD8,        Key::Numpad8},
            {   VK_NUMPAD9,        Key::Numpad9},
            {    VK_DIVIDE,   Key::NumpadDivide},
            {  VK_MULTIPLY, Key::NumpadMultiply},
            {  VK_SUBTRACT, Key::NumpadSubtract},
            {       VK_ADD,      Key::NumpadAdd},
            {   VK_DECIMAL,  Key::NumpadDecimal},
        } );
        if ( const Key* pValue = MapUtil::findValue( s_mapVirtualKey, vk ) )
            return *pValue;
        return Key::Unknown;
    }

    MouseButton InputKeyTable::mapWin32MouseButton( uint32 message, uintptr_t wParam )
    {
        switch ( message )
        {
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_LBUTTONDBLCLK:
                return MouseButton::Left;
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_RBUTTONDBLCLK:
                return MouseButton::Right;
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
            case WM_MBUTTONDBLCLK:
                return MouseButton::Middle;
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP:
            case WM_XBUTTONDBLCLK:
                return ( GET_XBUTTON_WPARAM( wParam ) == XBUTTON1 ) ? MouseButton::X1 : MouseButton::X2;
            default:
                return MouseButton::Count;
        }
    }

    const InputKeyTable::VkKeyPair* InputKeyTable::getWin32PollKeyTable( uint32& outCount )
    {
        outCount = static_cast<uint32>( sizeof( InputKeyTableWin32Internal::kArrPollKeys ) / sizeof( InputKeyTableWin32Internal::kArrPollKeys[0] ) );
        return InputKeyTableWin32Internal::kArrPollKeys;
    }
} // namespace sw
