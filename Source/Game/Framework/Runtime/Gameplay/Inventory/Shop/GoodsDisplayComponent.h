/**
 * @file GoodsDisplayComponent.h
 * @brief 물건 수만큼 메시를 보이는 컴포넌트입니다. 진열대, 몸에 든 짐 · 무기 · 옷, 말 · 차의 적재가 함께 씁니다.
 * @details 같은 오브젝트의 메시 가운데 이름이 `<아이템 id>_<번호>` 인 것이 그 아이템의 자리이고, 내용의 수만큼 앞 자리부터 보입니다(자리가 모자라면 다 보인다).
 *          수의 정본은 내용을 넣는 쪽(가게 · 짐칸)이라 이 컴포넌트는 저장하지 않는다. 불러온 뒤에는 정본 쪽이 다시 넣는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class GoodsDisplayComponent
     * @brief 내용(`setItems`)을 자기 오브젝트의 이름 붙은 메시로 보입니다. 게임 스레드의 틱 밖에서 부릅니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Goods Display", Tooltip = "Shows one mesh named <item>_<n> per item held: shelves, carried bags, vehicle cargo" )
    class SW_GAME_API GoodsDisplayComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( GoodsDisplayComponent );

        static constexpr int8 kNotSlot = -1; ///< `computeShown` 의 자리가 아닌 이름

        explicit GoodsDisplayComponent( GameObject& owner );
        ~GoodsDisplayComponent() override = default;

        /** @brief 자리 메시는 내용이 오기 전까지 감춥니다. */
        void onBeginPlay() override;

        /** @brief 내용을 바꾸고 메시의 보임을 맞춥니다. */
        void setItems( const ItemStackList& items );
        /** @brief 지금 보이는 @p itemID 의 메시 수입니다. */
        FUNCTION( Watch = "Goods.Shown", Tooltip = "Meshes shown for the item (key) by the GoodsDisplayComponent on target" )
        int32 countShown( const hashed_string& itemID ) const;

    private:
        friend struct GoodsDisplayComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 지금 내용으로 메시의 보임을 맞춥니다. */
        void apply();
        /**
         * @brief 자리 이름 @p listName 마다 보일지를 정합니다. `<id>_<번호>` 꼴의 이름만 자리이고, 같은 id 는 목록 차례로 내용의 수만큼 보입니다.
         * @param outListShown 이름마다 1(보임) · 0(감춤)이고, 자리가 아닌 이름은 `kNotSlot`(그대로)입니다.
         */
        static void computeShown( const ItemStackList& items, const vector<string>& listName, vector<int8>& outListShown );

    private:
        PROPERTY( NoSave )
        ItemStackList _items;
    };
} // namespace sw
