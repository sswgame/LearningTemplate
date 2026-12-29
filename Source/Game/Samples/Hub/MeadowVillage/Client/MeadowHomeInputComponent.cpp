#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HousingPartDef;
    struct ItemDef;

    /** @brief 입력 액션이 부지에 시키는 일입니다. */
    ENUM()
    enum class MeadowHomeCommand : uint8
    {
        Claim,       ///< 부지를 산다
        Expand,      ///< 다음 확장 단계를 산다
        ToggleVisit, ///< 방문을 열고 닫는다
        Use,         ///< `_part` 가구를 쓴다
        Deposit,     ///< `_part` 보관함에 `_item` 하나를 넣는다
        Withdraw,    ///< `_part` 보관함에서 `_item` 하나를 꺼낸다
        Craft,       ///< `_part` 작업대에서 `_targetID` 레시피를 만든다
        Resident     ///< 입주 NPC `_targetID` 와 `_activity` 를 한다(선물이면 `_item`)
    };

    /** @struct MeadowHomeAction @brief 입력 액션 하나와 그 일입니다. 걷는 폰이 없어 가구는 부품 id 로 고릅니다(그 부품의 첫 배치). */
    REFLECT()
    struct MeadowHomeAction
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "InputMap action" )
        hashed_string _action{};
        PROPERTY()
        MeadowHomeCommand _command{ MeadowHomeCommand::Use };
        PROPERTY( Tooltip = "Furniture part (Use, Deposit, Withdraw, Craft); the first placement of it is used" )
        CatalogKey<HousingPartDef> _part{};
        PROPERTY( Tooltip = "Recipe (Craft) or resident (Resident) id" )
        hashed_string _targetID{};
        PROPERTY( Tooltip = "Bag item moved (Deposit, Withdraw) or given (Resident)" )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Tooltip = "Reputation activity (Resident)" )
        hashed_string _activity{};
    };

    /**
     * @class MeadowHomeInputComponent
     * @brief 마을 집의 입력입니다. 같은 오브젝트의 `HousingPlotComponent` 에 표의 일을 시킵니다. 거절은 부지의 감시 값(`Housing.LastResult` · `Housing.LastUse`)에 남습니다.
     */
    REFLECT( Category = "Meadow", DisplayName = "Meadow Home Input", Tooltip = "Sends input actions to the housing plot on the same object: claim, expand, visits, furniture and residents" )
    class MeadowHomeInputComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit MeadowHomeInputComponent( GameObject& owner );
        ~MeadowHomeInputComponent() override;

    private:
        void updateView( GameObjectManager& manager, HousingPlotComponent& plot ) { dispatchInput( manager, plot ); }
        void submitInput( const GameModeInput& input, HousingPlotComponent& plot );
        /** @brief 부품 @p partID 의 첫 배치 id 입니다. 없으면 0 입니다. */
        static uint32 findFirstPlacement( const HousingPlotComponent& plot, const hashed_string& partID );
        static void   runAction( const MeadowHomeAction& action, HousingPlotComponent& plot );

    private:
        PROPERTY( Category = "Input", DisplayName = "Actions", Tooltip = "Input action -> what it does on the plot" )
        vector<MeadowHomeAction> _listAction{};
    };

    MeadowHomeInputComponent::MeadowHomeInputComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&MeadowHomeInputComponent::updateView, &MeadowHomeInputComponent::submitInput>() )
    {
    }

    MeadowHomeInputComponent::~MeadowHomeInputComponent() = default;

    void MeadowHomeInputComponent::submitInput( const GameModeInput& input, HousingPlotComponent& plot )
    {
        for ( const MeadowHomeAction& action : _listAction )
        {
            if ( input.wasActionTriggered( action._action ) )
                runAction( action, plot );
        }
    }

    uint32 MeadowHomeInputComponent::findFirstPlacement( const HousingPlotComponent& plot, const hashed_string& partID )
    {
        for ( const HousingPlacement& placement : plot.getLayout().getPlacements() )
        {
            if ( placement._partID == partID )
                return placement._placementID;
        }
        return 0; // 없는 배치 — 부지가 `NotFurniture` 로 거절한다
    }

    void MeadowHomeInputComponent::runAction( const MeadowHomeAction& action, HousingPlotComponent& plot )
    {
        switch ( action._command )
        {
            case MeadowHomeCommand::Claim:
            {
                (void)plot.claim();
                break;
            }
            case MeadowHomeCommand::Expand:
            {
                (void)plot.expand();
                break;
            }
            case MeadowHomeCommand::ToggleVisit:
            {
                (void)( plot.isOpenToVisitors() ? plot.closeVisit() : plot.openVisit() );
                break;
            }
            case MeadowHomeCommand::Use:
            {
                (void)plot.use( findFirstPlacement( plot, action._part.key() ) );
                break;
            }
            case MeadowHomeCommand::Deposit:
            {
                (void)plot.deposit( findFirstPlacement( plot, action._part.key() ), action._item.key(), 1 );
                break;
            }
            case MeadowHomeCommand::Withdraw:
            {
                (void)plot.withdraw( findFirstPlacement( plot, action._part.key() ), action._item.key(), 1 );
                break;
            }
            case MeadowHomeCommand::Craft:
            {
                (void)plot.craft( findFirstPlacement( plot, action._part.key() ), action._targetID );
                break;
            }
            case MeadowHomeCommand::Resident:
            {
                (void)plot.visitResident( action._targetID, action._activity, action._item.key() );
                break;
            }
        }
    }
} // namespace sw

#include "MeadowHomeInputComponent.cpp.gen.inl"
