/**
 * @file CommerceKioskComponent.h
 * @brief 상거래 시연의 창구(NPC · 단말)입니다. `_demoName` 오브젝트의 `CommerceDemoComponent` 가 만든 줄을 `RowPanelScreen` 으로 보이고, 누른 줄을 그 컴포넌트에 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CommerceDemoComponent;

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
} // namespace sw
