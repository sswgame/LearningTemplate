#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/SRPGCursorComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSRPGCursorField{};
        template <>
        constexpr PrivateField<&SRPGCursorComponent::_cursor> kSRPGCursorField<struct Cursor>{};
        template <>
        constexpr PrivateField<&SRPGCursorComponent::_listThreat> kSRPGCursorField<struct Threat>{};
        template <>
        constexpr PrivateField<&SRPGCursorComponent::_screen> kSRPGCursorField<struct Screen>{};
    } // namespace

    /**
     * @struct SRPGCursorDevEntries
     * @brief `SRPGCursorComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SRPGCursorDevEntries final : DevEntryExtension<SRPGCursorDevEntries, SRPGCursorComponent>
    {
        REFLECT_BODY();

        // ---- 자동화 감시 값이 읽는 것 ----
        FUNCTION( Watch = "SRPG.CursorX", Tooltip = "Cursor cell X" )
        int32 getCursorX() const { return kSRPGCursorField<Cursor>.read( getTarget() )._x; }
        FUNCTION( Watch = "SRPG.CursorY", Tooltip = "Cursor cell Y" )
        int32 getCursorY() const { return kSRPGCursorField<Cursor>.read( getTarget() )._y; }
        FUNCTION( Watch = "SRPG.ThreatCells", Tooltip = "Cells the unit under the cursor can strike (0 when the cursor is on no living unit)" )
        int32 getThreatCells() const { return static_cast<int32>( kSRPGCursorField<Threat>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "SRPG.Screen", Tooltip = "HUD screen open over the field (0 none, 1 develop tree, 2 draw)" )
        int32 getScreen() const { return static_cast<int32>( kSRPGCursorField<Screen>.read( getTarget() ) ); }
    };
} // namespace sw

#include "SRPGCursorDevEntries.cpp.gen.inl"
