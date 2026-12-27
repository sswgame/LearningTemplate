#include "pch.h"

#include "Engine/UI/Accessibility/ATSPIMapping.h"

#include "Core/Container/EnumArray.h"

namespace sw
{
    namespace
    {
        constexpr int32 kStateBitsPerWord = 32; ///< AT-SPI 상태 집합은 32 비트 낱말 배열이다

        /** @brief `AtspiStateType` 번호 중 쓰는 것(atspi-constants.h). */
        namespace ATSPIState
        {
            inline constexpr uint32 kChecked   = 4;
            inline constexpr uint32 kEditable  = 7;
            inline constexpr uint32 kEnabled   = 8;
            inline constexpr uint32 kFocusable = 11;
            inline constexpr uint32 kFocused   = 12;
            inline constexpr uint32 kPressed   = 20;
            inline constexpr uint32 kSensitive = 24;
            inline constexpr uint32 kShowing   = 25;
            inline constexpr uint32 kVisible   = 30;
            inline constexpr uint32 kCheckable = 41;
            inline constexpr uint32 kReadOnly  = 43;
        } // namespace ATSPIState

        void setBit( ATSPIStateSet& inoutSet, uint32 state )
        {
            inoutSet._word[state / kStateBitsPerWord] |= 1u << ( state % kStateBitsPerWord );
        }
    } // namespace

    namespace
    {
        /** @brief 역할 하나의 AT-SPI 값입니다. */
        struct ATSPIRoleRow
        {
            uint32      _role;       ///< `AtspiRole` 번호(atspi-constants.h)
            const utf8* _pName;      ///< `GetRoleName` 이 내는 글
            uint32      _interfaces; ///< Component 말고 더 노출하는 인터페이스(`ATSPIInterface` 비트)
        };

        constexpr auto kArrRoleRow = EnumArray<AccessibleRole, ATSPIRoleRow>::makeKeyed( {
            {       AccessibleRole::None,                            { 0, "invalid", 0 }}, // ATSPI_ROLE_INVALID
            {      AccessibleRole::Group,                             { 39, "panel", 0 }}, // PANEL
            {       AccessibleRole::Text,                             { 29, "label", 0 }}, // LABEL
            {      AccessibleRole::Image,                             { 27, "image", 0 }}, // IMAGE
            {     AccessibleRole::Button, { 43, "push button", ATSPIInterface::kAction }}, // PUSH_BUTTON
            {   AccessibleRole::CheckBox,    { 7, "check box", ATSPIInterface::kAction }}, // CHECK_BOX
            {     AccessibleRole::Slider,       { 51, "slider", ATSPIInterface::kValue }}, // SLIDER
            {AccessibleRole::ProgressBar, { 42, "progress bar", ATSPIInterface::kValue }}, // PROGRESS_BAR
            {   AccessibleRole::ComboBox,   { 11, "combo box", ATSPIInterface::kAction }}, // COMBO_BOX
            { AccessibleRole::SpinButton, { 52, "spin button", ATSPIInterface::kAction }}, // SPIN_BUTTON
            {  AccessibleRole::TextInput,                              { 61, "text", 0 }}, // TEXT
            {       AccessibleRole::List,                              { 31, "list", 0 }}, // LIST
        } );
    } // namespace

    uint32 ATSPIMapping::getRole( AccessibleRole role )
    {
        return kArrRoleRow[role]._role;
    }

    const utf8* ATSPIMapping::getRoleName( AccessibleRole role )
    {
        return kArrRoleRow[role]._pName;
    }

    ATSPIStateSet ATSPIMapping::makeStateSet( AccessibleRole role, uint32 states )
    {
        ATSPIStateSet result;
        setBit( result, ATSPIState::kVisible );
        setBit( result, ATSPIState::kShowing );
        if ( ( states & AccessibleState::kDisabled ) == 0 )
        {
            setBit( result, ATSPIState::kEnabled );
            setBit( result, ATSPIState::kSensitive );
        }
        if ( ( states & AccessibleState::kFocusable ) != 0 )
            setBit( result, ATSPIState::kFocusable );
        if ( ( states & AccessibleState::kFocused ) != 0 )
            setBit( result, ATSPIState::kFocused );
        if ( role == AccessibleRole::CheckBox )
            setBit( result, ATSPIState::kCheckable );
        if ( ( states & AccessibleState::kChecked ) != 0 )
            setBit( result, ATSPIState::kChecked );
        if ( ( states & AccessibleState::kPressed ) != 0 )
            setBit( result, ATSPIState::kPressed );
        if ( role == AccessibleRole::TextInput && ( states & AccessibleState::kReadOnly ) == 0 )
            setBit( result, ATSPIState::kEditable );
        if ( ( states & AccessibleState::kReadOnly ) != 0 )
            setBit( result, ATSPIState::kReadOnly );
        return result;
    }

    uint32 ATSPIMapping::getInterfaces( AccessibleRole role )
    {
        return ATSPIInterface::kComponent | kArrRoleRow[role]._interfaces;
    }
} // namespace sw
