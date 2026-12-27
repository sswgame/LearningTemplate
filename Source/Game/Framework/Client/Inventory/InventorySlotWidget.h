/**
 * @file InventorySlotWidget.h
 * @brief 인벤토리 화면의 가방 칸 · 장비 칸 단추입니다. 가방 칸은 왼쪽 누름 · 끌어 놓기 · 오른쪽 누름 · 길게 누르기를 화면(`InventoryScreen`)에 알립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Widgets/ButtonWidget.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class InventoryScreen;
    struct EquipmentSlot;
    struct InventoryCommand;

    /**
     * @class InventorySlotWidget
     * @brief 가방 칸 하나의 단추입니다. 클릭 · 확인(패드 A)은 집기 · 놓기(`InventoryScreen::onSlotClicked`)이고, 끌어 다른 칸에 놓으면 옮기기, 오른쪽 누름은 동작 메뉴입니다.
     * @details 엔진 UI 에는 끌어 놓기 이벤트가 없다 — 누른 칸이 포인터를 잡고(`ButtonWidget`), 뗀 자리가 자기 밖이면 화면이 그 자리의 칸을 찾아 옮긴다(언리얼 UMG 의 DragDropOperation 자리).
     *          길게 누르기는 화면이 누른 시간을 세어 동작 메뉴를 연다(터치 — 입력 맵의 hold 문턱).
     */
    REFLECT( Abstract )
    class SW_GAME_API InventorySlotWidget : public ButtonWidget
    {
    public:
        REFLECT_BODY( Override );

        InventorySlotWidget( InventoryScreen& screen, int32 bagSlot );
        ~InventorySlotWidget() override;

        UIReply onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase ) override;

        int32 getBagSlot() const { return _bagSlot; }

    protected:
        /** @brief 클릭을 화면에 바로 알립니다(코드가 단 칸이라 문서 명령 글을 거치지 않는다). */
        void handleClick() override;

    private:
        InventoryScreen& _screen; ///< 이 칸을 만든 화면(화면이 트리를 소유하므로 칸보다 오래 산다)
        int32            _bagSlot;
    };

    /**
     * @class InventoryEquipSlotWidget
     * @brief 장비 칸 하나의 단추입니다. 클릭 · 확인은 제 화면에 끼기 · 벗기를 알리고(`InventoryScreen::onEquipSlotClicked`), 끼고 벗을 장비 칸 이름을 형식에 듭니다.
     * @details 위젯 이름은 문서 · 스타일 · 시나리오가 찾는 글이라 칸을 정하지 않는다(이름을 바꿔도 같은 칸). 유니티 `VisualElement.userData`, 언리얼 `UListView` 항목 객체 자리.
     */
    REFLECT( Abstract )
    class SW_GAME_API InventoryEquipSlotWidget : public ButtonWidget
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 장비 패널의 단추 하나와 그 단추가 든 칸입니다. */
        struct SlotMatch
        {
            InventoryEquipSlotWidget* _pButton;
            const EquipmentSlot*      _pSlot;
        };

        explicit InventoryEquipSlotWidget( const hashed_string& equipSlot );
        ~InventoryEquipSlotWidget() override;

        const hashed_string& getEquipSlot() const { return _equipSlot; }
        /** @brief @p listSlot 에서 이 단추의 칸입니다(칸 이름으로 찾고 순서는 보지 않는다). 없으면 nullptr 입니다. */
        const EquipmentSlot* findSlot( const vector<EquipmentSlot>& listSlot ) const;
        /**
         * @brief @p panel 의 자식 가운데 장비 칸 단추를 골라 @p listSlot 의 제 칸과 자식 순서대로 짝짓습니다. 화면의 `refresh` 가 이 짝으로 글을 채운다.
         * @details 문서가 패널에 둔 다른 자식(머리글)과 @p listSlot 에 없는 칸의 단추는 건너뛴다. 패널 순서와 칸 순서가 달라도 단추가 든 칸으로 짝이 정해진다.
         */
        static vector<SlotMatch> matchPanelChildren( PanelWidget& panel, const vector<EquipmentSlot>& listSlot );
        /** @brief 집은 가방 칸 @p heldSlot 을 이 칸에 끼는 명령입니다. 집은 것이 없으면(`InventoryCommand::kNoSlot`) 이 칸을 벗기는 명령입니다. */
        InventoryCommand makeCommand( int32 heldSlot ) const;

    protected:
        /** @brief 클릭을 이 단추가 든 화면(`InventoryScreen`)에 바로 알립니다. 다른 화면의 트리에 있으면 알릴 곳이 없습니다. */
        void handleClick() override;

    private:
        hashed_string _equipSlot; ///< `EquipmentSlot::_name`
    };
} // namespace sw
