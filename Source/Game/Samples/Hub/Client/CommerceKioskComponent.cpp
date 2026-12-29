/**
 * @file CommerceKioskComponent.cpp
 * @brief 상거래 시연의 창구(NPC · 단말)입니다. `_demoName` 오브젝트의 `CommerceDemoComponent` 가 만든 줄을 `RowPanelScreen` 으로 보이고, 누른 줄을 그 컴포넌트에 넘깁니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Samples/Hub/FeatureDemo/CommerceDemoComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CommerceKioskComponent
     * @brief 창구 화면을 여는 클라이언트 컴포넌트입니다. 같은 오브젝트에 `InteractableComponent` 가 있고 `_type` 를 적으면 상호작용이 그 화면을 엽니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Commerce Counter", Tooltip = "Counter screens of the commerce demo on the same object" )
    class CommerceKioskComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit CommerceKioskComponent( GameObject& owner );
        ~CommerceKioskComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;

        /** @brief 창구 @p type 의 화면을 이 창구가 선 곳(`_place`)으로 엽니다. 시연 컴포넌트가 없거나 시작 전이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool openPanel( const hashed_string& type );

        FUNCTION( Watch = "Commerce.PanelOpen", Tooltip = "Whether a commerce panel screen is open" )
        bool isPanelOpen() const { return _screen.find() != nullptr; }

    private:
        /** @brief `_demoName` 오브젝트의 시연 컴포넌트입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] CommerceDemoComponent* findDemo() const;
        void                                 handleUsed( const GameObject& user );
        void                                 populateRows( vector<PanelRow>& outListRow );
        void                                 handleRow( int32 row );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Tooltip = "RowPanelScreen document of the counter screens" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Counter", DisplayName = "Demo Object", Tooltip = "Object holding the CommerceDemoComponent" )
        hashed_string _demoName{};
        PROPERTY( Category = "Counter", DisplayName = "Place", Tooltip = "Where this counter stands (parcels are claimed and jobs handed in here)" )
        hashed_string _place{};
        PROPERTY( Category = "Counter", DisplayName = "Type", Tooltip = "Panel opened when a character uses this object (empty: dev command only)" )
        hashed_string _type{};
        Subscription  _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
    };

    CommerceKioskComponent::CommerceKioskComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( false );
    }

    CommerceKioskComponent::~CommerceKioskComponent() = default;

    void CommerceKioskComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _type.empty() )
            return; // 개발 명령으로만 여는 창구다
        _usedSubscription = InteractableComponent::registerCompleted<&CommerceKioskComponent::handleUsed>( *this );
        if ( _usedSubscription.isActive() == false )
            SW_LOG_ERROR_ID( "CommerceCounter.NoInteractable", "Commerce counter '%#' has no InteractableComponent - nothing can open it", getOwnerName().c_str() );
    }

    void CommerceKioskComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen.reset();
        Component::onEndPlay();
    }

    bool CommerceKioskComponent::openPanel( const hashed_string& type )
    {
        UISubsystem* const           pUI    = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        CommerceDemoComponent* const pDemo  = findDemo();
        const bool                   bReady = pUI != nullptr && pDemo != nullptr;
        if ( bReady == false || pDemo->selectKiosk( type, _place ) == false )
            return false;
        _screen.reset(); // 앞 창구의 화면을 닫고 연다
        _screen = RowPanelScreen::openOwned<&CommerceKioskComponent::populateRows, &CommerceKioskComponent::handleRow>( *pUI, _panelDocument.path(), *this );
        return _screen.isHeld();
    }

    CommerceDemoComponent* CommerceKioskComponent::findDemo() const
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pObject  = pManager != nullptr ? pManager->findGameObjectByName( _demoName ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<CommerceDemoComponent>() : nullptr;
    }

    void CommerceKioskComponent::handleUsed( const GameObject& /*user*/ )
    {
        if ( openPanel( _type ) == false )
            SW_LOG_WARNING_ID( "CommerceCounter.OpenRefused", "Commerce counter '%#' could not open the '%#' panel", getOwnerName().c_str(), _type.c_str() );
    }

    void CommerceKioskComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        CommerceDemoComponent* const pDemo = findDemo();
        if ( pDemo == nullptr )
            return;
        vector<CommerceKioskRow> listRow;
        pDemo->collectKioskRows( listRow );
        for ( const CommerceKioskRow& row : listRow )
        {
            outListRow.push_back( PanelRow{ row._label, hashed_string{}, row._bEnabled ? hashed_string( PanelRow::kIndexed ) : hashed_string{} } );
        }
    }

    void CommerceKioskComponent::handleRow( int32 row )
    {
        CommerceDemoComponent* const pDemo = findDemo();
        if ( pDemo != nullptr )
            (void)pDemo->pickRow( row ); // 거절된 까닭은 다시 만든 줄의 머리에 보인다
    }
} // namespace sw

#include "CommerceKioskComponent.cpp.gen.inl"
