#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGameMacroField{};
        template <>
        constexpr PrivateField<&GameMacroComponent::_runner> kGameMacroField<struct Runner>{};
    } // namespace

    /**
     * @struct GameMacroDevEntries
     * @brief `GameMacroComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct GameMacroDevEntries final : DevEntryExtension<GameMacroDevEntries, GameMacroComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Macro.Running", Tooltip = "Name of the running macro on target" )
        string describeRunning() const { return getRunner().isRunning() ? string( getRunner()._running.c_str() ) : string( "-" ); }
        FUNCTION( Watch = "Macro.Actions", Tooltip = "Actions taken by macros on target" )
        int32 countActions() const { return getRunner()._actionCount; }
        FUNCTION( Watch = "Macro.Text", Tooltip = "Share text of a macro on target" )
        string describeMacro( const hashed_string& name ) const
        {
            const GameMacro* const pMacro = getTarget().findMacro( name );
            return pMacro != nullptr ? pMacro->toText() : string( "-" );
        }

    private:
        const GameMacroRunner& getRunner() const { return kGameMacroField<Runner>.read( getTarget() ); }
    };
} // namespace sw

#include "GameMacroDevEntries.cpp.gen.inl"
