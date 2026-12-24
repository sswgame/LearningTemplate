/**
 * @file CommerceCounterComponent.h
 * @brief 상거래 시연의 창구 화면입니다. 같은 오브젝트의 `CommerceDemoComponent` 가 만든 줄을 `RowPanelScreen` 으로 보이고, 누른 줄을 그 컴포넌트에 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CommerceCounterComponent
     * @brief 창구 화면을 여는 클라이언트 컴포넌트입니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Commerce Counter", Tooltip = "Counter screens of the commerce demo on the same object" )
    class CommerceCounterComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit CommerceCounterComponent( GameObject& owner );
        ~CommerceCounterComponent() override;

        void onEndPlay() override;

        /** @brief 창구 @p kind 의 화면을 엽니다. 시연 컴포넌트가 없거나 시작 전이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool openPanel( const hashed_string& kind );

        FUNCTION( Watch = "Commerce.PanelOpen", Tooltip = "Whether a commerce panel screen is open" )
        bool isPanelOpen() const { return _screen.find() != nullptr; }

    private:
        void buildRows( vector<PanelRow>& outListRow );
        void handleRow( int32 row );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Tooltip = "RowPanelScreen document of the counter screens" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
    };
} // namespace sw
