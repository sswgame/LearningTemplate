/**
 * @file WardrobeComponent.h
 * @brief 상호작용하면 사용한 캐릭터의 꾸미기 화면(`CustomizationScreen`)을 여는 옷장 컴포넌트입니다(심즈 · 와우 이발소의 거울 자리).
 * @details 같은 오브젝트의 `InteractableComponent` 완료를 듣는다. 클라이언트 전용 소스다(전용 서버는 짓지 않는다). 화면은 외형 컴포넌트를 직접 잡지 않고
 *          이 컴포넌트를 약하게 빌려 사용한 오브젝트의 핸들로 다시 찾는다 — 화면은 엔진 UI 소유라 씬보다 오래 살 수 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/WeakRef.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectHandle;
    struct UIDocumentAsset;
    class CharacterAppearanceComponent;

    REFLECT( Category = "Character", DisplayName = "Wardrobe", Tooltip = "Using it opens the appearance customization screen for the user" )
    class SW_GAME_API WardrobeComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit WardrobeComponent( GameObject& owner );
        ~WardrobeComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;

        /** @brief 사용한 쪽 @p user 의 외형 컴포넌트입니다. 오브젝트가 사라졌거나 외형이 없으면 nullptr 입니다. */
        CharacterAppearanceComponent* findAppearance( GameObjectHandle user ) const;
        /** @brief 화면이 이 컴포넌트를 약하게 빌리는 출처입니다(`WeakRef`). */
        Subscription::Target<>& getSubscriptionTarget() { return _subscriptionTarget; }

    private:
        /** @brief 상호작용 완료 — 화면을 엽니다. 이미 열려 있으면 아무것도 하지 않습니다. */
        void handleUsed( const GameObject& user );

    private:
        PROPERTY( Required, Category = "UI", DisplayName = "Screen Document", Tooltip = "Customization screen document (*.ui.xml)" )
        AssetRef<UIDocumentAsset> _screenDocument{};
        Subscription              _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
        PROPERTY( NoSave )
        Subscription::Target<> _subscriptionTarget; ///< 맨 끝 멤버 — 먼저 닫혀, 다른 멤버가 사라지는 동안 화면이 컴포넌트를 돌려받지 않는다
    };
} // namespace sw
