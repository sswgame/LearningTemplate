/**
 * @file RaisingScreenComponent.h
 * @brief 육성 화면입니다. 대상(`RaisingComponent`)의 상태 · 능력치와 활동을 줄로 보이고, 활동 줄을 누르면 일정 칸을 씁니다.
 * @details 같은 오브젝트의 상호작용(`InteractableComponent`)이 끝나면 엽니다. 대상은 씬의 오브젝트 이름으로 적고, 비우면 같은 오브젝트입니다.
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
    class RaisingComponent;

    /**
     * @class RaisingScreenComponent
     * @brief 육성 대상 하나의 줄 화면입니다.
     */
    REFLECT( Category = "UI", DisplayName = "Raising Screen", Tooltip = "Shows the stats and activities of one raised subject" )
    class SW_GAME_API RaisingScreenComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( RaisingScreenComponent );

        explicit RaisingScreenComponent( GameObject& owner );
        ~RaisingScreenComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;

        /** @brief 화면을 엽니다. 이미 열렸거나 대상이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool openScreen();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickRow( int32 row );

        // 줄 명령이다(`RowPanelScreen::runCommand`).
        FUNCTION( Category = "Raising Screen Row", Tooltip = "Spend a schedule slot on the activity id" )
        bool performActivity( const hashed_string& id, int32 argument );

    private:
        friend struct RaisingScreenComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief `_subject` 의(비면 같은 오브젝트의) 육성 컴포넌트입니다. 없으면 nullptr 입니다. */
        RaisingComponent* findSubject() const;
        void              handleUsed( const GameObject& user );
        /** @brief 지금 줄 목록을 만듭니다. 상태 줄, 능력치 줄, 활동 줄(데이터 차례) 순서입니다. */
        void populateRows( vector<PanelRow>& outListRow );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Raising", DisplayName = "Subject", Tooltip = "Name of the raised object (empty: this object)" )
        hashed_string _subject{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
        Subscription  _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
    };
} // namespace sw
