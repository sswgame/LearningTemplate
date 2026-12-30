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

        void setBit( ATSPIMapping::StateSet& inoutSet, uint32 state )
        {
            inoutSet._word[state / kStateBitsPerWord] |= 1u << ( state % kStateBitsPerWord );
        }

        /** @brief 역할 하나의 AT-SPI 값입니다. */
        struct ATSPIRoleRow
        {
            uint32         _role;       ///< `AtspiRole` 번호(atspi-constants.h)
            ATSPIInterface _interfaces; ///< Component 말고 더 노출하는 인터페이스(`ATSPIInterface` 비트)
            const utf8*    _pName;      ///< `GetRoleName` 이 내는 글
        };

        constexpr auto kArrRoleRow = EnumArray<AccessibleRole, ATSPIRoleRow>::makeKeyed( {
            {       AccessibleRole::None,        { 0, ATSPIInterface::None, "invalid" }}, // ATSPI_ROLE_INVALID
            {      AccessibleRole::Group,         { 39, ATSPIInterface::None, "panel" }}, // PANEL
            {       AccessibleRole::Text,         { 29, ATSPIInterface::None, "label" }}, // LABEL
            {      AccessibleRole::Image,         { 27, ATSPIInterface::None, "image" }}, // IMAGE
            {     AccessibleRole::Button, { 43, ATSPIInterface::Action, "push button" }}, // PUSH_BUTTON
            {   AccessibleRole::CheckBox,    { 7, ATSPIInterface::Action, "check box" }}, // CHECK_BOX
            {     AccessibleRole::Slider,       { 51, ATSPIInterface::Value, "slider" }}, // SLIDER
            {AccessibleRole::ProgressBar, { 42, ATSPIInterface::Value, "progress bar" }}, // PROGRESS_BAR
            {   AccessibleRole::ComboBox,   { 11, ATSPIInterface::Action, "combo box" }}, // COMBO_BOX
            { AccessibleRole::SpinButton, { 52, ATSPIInterface::Action, "spin button" }}, // SPIN_BUTTON
            {  AccessibleRole::TextInput,          { 61, ATSPIInterface::None, "text" }}, // TEXT
            {       AccessibleRole::List,          { 31, ATSPIInterface::None, "list" }}, // LIST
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

    ATSPIMapping::StateSet ATSPIMapping::makeStateSet( AccessibleRole role, AccessibleState states )
    {
        StateSet result;
        setBit( result, ATSPIState::kVisible );
        setBit( result, ATSPIState::kShowing );
        if ( EnumUtil::hasAnyFlag( states, AccessibleState::Disabled ) == false )
        {
            setBit( result, ATSPIState::kEnabled );
            setBit( result, ATSPIState::kSensitive );
        }
        if ( EnumUtil::hasAnyFlag( states, AccessibleState::Focusable ) )
            setBit( result, ATSPIState::kFocusable );
        if ( EnumUtil::hasAnyFlag( states, AccessibleState::Focused ) )
            setBit( result, ATSPIState::kFocused );
        if ( role == AccessibleRole::CheckBox )
            setBit( result, ATSPIState::kCheckable );
        if ( EnumUtil::hasAnyFlag( states, AccessibleState::Checked ) )
            setBit( result, ATSPIState::kChecked );
        if ( EnumUtil::hasAnyFlag( states, AccessibleState::Pressed ) )
            setBit( result, ATSPIState::kPressed );
        if ( role == AccessibleRole::TextInput && EnumUtil::hasAnyFlag( states, AccessibleState::ReadOnly ) == false )
            setBit( result, ATSPIState::kEditable );
        if ( EnumUtil::hasAnyFlag( states, AccessibleState::ReadOnly ) )
            setBit( result, ATSPIState::kReadOnly );
        return result;
    }

    ATSPIInterface ATSPIMapping::getInterfaces( AccessibleRole role )
    {
        return ATSPIInterface::Component | kArrRoleRow[role]._interfaces;
    }
} // namespace sw
