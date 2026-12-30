#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Dialogue/CaseViewComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRecord.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCaseViewField{};
        template <>
        constexpr PrivateField<&CaseViewComponent::_page> kCaseViewField<struct Page>{};
        template <>
        constexpr PrivateField<&CaseViewComponent::_bTwitching> kCaseViewField<struct Twitching>{};
    } // namespace

    /**
     * @struct CaseViewDevEntries
     * @brief `CaseViewComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CaseViewDevEntries final : DevEntryExtension<CaseViewDevEntries, CaseViewComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Case.Page", Tooltip = "Page of the case menu" )
        CaseViewPage getPage() const { return kCaseViewField<Page>.read( getTarget() ); }
        FUNCTION( Watch = "Case.Rows", Tooltip = "Rows of the current page" )
        uint32 countRows() const
        {
            vector<PanelRow>         listRow;
            DialogueRunnerComponent* pRunner = getTarget().getOwner().getComponent<DialogueRunnerComponent>();
            if ( pRunner == nullptr )
                return 0;
            if ( getPage() == CaseViewPage::Actions )
                ReflectedMethod<void( const DialogueRunnerComponent&, vector<PanelRow>& )>::call( getTarget(), "populateActionRows", *pRunner, listRow );
            else if ( getPage() == CaseViewPage::Record )
                ReflectedMethod<void( const DialogueRunnerComponent&, vector<PanelRow>& )>::call( getTarget(), "populateRecordRows", *pRunner, listRow );
            else
                return static_cast<uint32>( pRunner->getRecord().getBacklog().size() ) + 1;
            return static_cast<uint32>( listRow.size() );
        }
        FUNCTION( Watch = "Case.Twitch", Tooltip = "1 while the witness is twitching" )
        bool isWitnessTwitching() const { return kCaseViewField<Twitching>.read( getTarget() ); }
        FUNCTION( Watch = "Case.SpeedLines", Tooltip = "1 while the speed lines are on" )
        bool areSpeedLinesOn() const { return isObjectOn( getTarget()._speedLines ); }
        FUNCTION( Watch = "Case.Model", Tooltip = "1 while the 3D model of the examined entry is on" )
        bool isModelShown() const
        {
            const DialogueRunnerComponent* pRunner = getTarget().getOwner().getComponent<DialogueRunnerComponent>();
            if ( pRunner == nullptr )
                return false;
            const CaseInspectModel* pModel = VectorUtil::findBy<&CaseInspectModel::_evidence>( getTarget()._listModel, pRunner->getInspected() );
            return pModel != nullptr && isObjectOn( pModel->_object );
        }

    private:
        /** @brief 씬 오브젝트 @p handle 이 켜져 있는지입니다. */
        bool isObjectOn( GameObjectHandle handle ) const
        {
            const GameObjectManager* pManager = getTarget().getOwner().getManager();
            const GameObject*        pObject  = pManager != nullptr && handle.isValid() ? pManager->resolveGameObject( handle ) : nullptr;
            return pObject != nullptr && pObject->isActiveSelf();
        }
    };
} // namespace sw

#include "CaseViewDevEntries.cpp.gen.inl"
