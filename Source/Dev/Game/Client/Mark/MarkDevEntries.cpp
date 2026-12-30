#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Client/Mark/MarkComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kMarkField{};
        template <>
        constexpr PrivateField<&MarkComponent::_board> kMarkField<struct Board>{};
        template <>
        constexpr PrivateField<&MarkComponent::_listTeamMark> kMarkField<struct TeamMark>{};
        template <>
        constexpr PrivateField<&MarkComponent::_listOutlined> kMarkField<struct Outlined>{};
    } // namespace

    /**
     * @struct MarkDevEntries
     * @brief `MarkComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct MarkDevEntries final : DevEntryExtension<MarkDevEntries, MarkComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Mark.Count", Tooltip = "Number of marks placed by the target" )
        int32 countMarks() const { return static_cast<int32>( getBoard().getMarks().size() ); }
        FUNCTION( Watch = "Mark.Types", Tooltip = "Types of the marks of the target, oldest first" )
        string describeTypes() const
        {
            StringBuilder<constant::buffer::kMax256> builder;
            for ( const PingBoard::Mark& mark : getBoard().getMarks() )
            {
                builder.appendFormat( "%#%#", builder.view().empty() ? "" : ",", EnumNameCache::getEnumName( mark._type ) );
            }
            return builder.view().empty() ? string( "-" ) : builder.toString();
        }
        FUNCTION( Watch = "Mark.NewestX", Tooltip = "World X of the newest mark of the target (0 when none)" )
        float32 getNewestPositionX() const { return getBoard().getMarks().empty() ? 0.0f : getBoard().getMarks().back()._position._x; }
        FUNCTION( Watch = "Mark.Team", Tooltip = "Team marks of the co-op group drawn by the target" )
        int32 countTeamMarks() const { return static_cast<int32>( kMarkField<TeamMark>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Mark.Outlined", Tooltip = "Tagged targets outlined through walls by the target" )
        int32 countOutlined() const { return static_cast<int32>( kMarkField<Outlined>.read( getTarget() ).size() ); }

    private:
        const PingBoard& getBoard() const { return kMarkField<Board>.read( getTarget() ); }
    };
} // namespace sw

#include "MarkDevEntries.cpp.gen.inl"
