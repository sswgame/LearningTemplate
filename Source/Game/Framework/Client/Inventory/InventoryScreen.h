/**
 * @file InventoryScreen.h
 * @brief 인벤토리 화면입니다. 캐릭터 장비 컴포넌트(`CharacterEquipmentComponent`)의 가방 칸 격자 · 장비 칸 · 능력치 · 무게를 보이고, 모든 조작을 `InventoryCommand` 로 냅니다.
 * @details 문서(`.ui.xml`)는 호출하는 게임이 준다(견본 `Content/common/ui/inventory/inventory.ui.xml`). 갖출 위젯: 칸을 담을 패널 `Grid`, 장비 칸 단추를 담을 패널 `Equipment`,
 *          글 `Details` · `Stats` · `Weight` · `Status`, 동작 메뉴 패널 `Actions`(명령 `ActUse` · `ActEquip` · `ActSplit` · `ActDrop` · `ActClose` 단추, 처음엔 접힘), 명령 `Sort` · `Filter` · `Close` 단추.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/WeakRef.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class InventoryViewModel @brief 인벤토리 문서가 `{bind:_details}` · `_stats` · `_weight` · `_status` 로 읽는 값입니다. */
    REFLECT()
    class SW_GAME_API InventoryViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        void setDetails( const string& text ) { (void)SW_SET_VIEW_MODEL_FIELD( _details, text ); }
        void setStats( const string& text ) { (void)SW_SET_VIEW_MODEL_FIELD( _stats, text ); }
        void setWeight( const string& text ) { (void)SW_SET_VIEW_MODEL_FIELD( _weight, text ); }
        void setStatus( const string& text ) { (void)SW_SET_VIEW_MODEL_FIELD( _status, text ); }

    private:
        PROPERTY( DisplayName = "Details" )
        string _details{};
        PROPERTY( DisplayName = "Stats" )
        string _stats{};
        PROPERTY( DisplayName = "Weight" )
        string _weight{};
        PROPERTY( DisplayName = "Status" )
        string _status{};
    };
} // namespace sw

namespace sw
{
    class CharacterEquipmentComponent;
    class InventorySlotWidget;
    class UISubsystem;

    /** @brief 가방 화면의 위젯 명령입니다. 이름이 문서의 `_command` 글이고, `InventoryScreen::onCommand` 입구에서 한 번 열거로 바꾼다. */
    ENUM()
    enum class InventoryScreenCommand : uint8
    {
        Slot = 0,  ///< 가방 칸(코드가 단다)
        EquipSlot, ///< 장비 칸(코드가 단다)
        Sort,
        Filter,
        Close,
        ActClose,
        ActUse,
        ActEquip,
        ActSplit,
        ActDrop,
        ActSocket,      ///< 메뉴를 열기 전에 집은 아이템을 이 장비의 첫 빈 어빌리티 칸에 끼운다
        ActUnsocket,    ///< 마지막으로 채운 어빌리티 칸을 뺀다
        ActEnhance,     ///< 한 단계 강화한다
        ActDisassemble, ///< 확인을 받고 분해한다
        ActNextForm,    ///< 진화 분기가 여럿이면 다음 분기를 고른다(고른 아이템 이름을 상태 줄에 보인다)
        ActEvolve,      ///< 고른 분기로 진화한다. 메뉴를 닫으면 취소다
        ActDevolve,     ///< 진화 앞 아이템으로 되돌린다
        ActNextLock,    ///< 재설정에서 남길 앞줄 수를 하나 늘린다(끝이면 0, 상태 줄에 보인다)
        ActReroll       ///< 남긴 줄 밖의 부옵션을 다시 굴린다
    };

    /**
     * @class InventoryScreen
     * @brief 가방 · 장비 화면입니다(디아블로 · 와우 · 젤다의 가방, 언리얼 Lyra 인벤토리 위젯 자리).
     * @details 집기 · 놓기. 칸을 누르거나 확인(패드 A)하면 그 칸을 집고, 다른 칸에서 다시 누르면 옮긴다(같은 아이템이면 겹치고 다르면 바꾼다). 마우스로 끌어 다른 칸에 놓아도 같다.
     *          장비 칸을 누르면 집은 칸을 그 칸에 끼고, 집은 것이 없으면 벗긴다. 패드 · 키보드는 포커스 이동(방향 이웃) + 확인으로 같은 일을 한다.
     *          동작 메뉴. 오른쪽 누름 · 길게 누르기 · `UI.ContextMenu`(패드 X · 메뉴 키)가 그 칸의 메뉴(사용 · 장착 · 나누기 · 버리기)를 연다. 나누기 · 여러 개 버리기는 수량 대화 상자다.
     *          정렬 · 거르기. 정렬은 `Sort` 명령, 거르기는 분류를 차례로 돌며 맞지 않는 칸을 끈다. 툴팁. 칸의 툴팁 · `Details` 글은 이름 · 설명 · 수치이고 이름 · 설명은 현지화 키다.
     *          버린 조각은 캐릭터 앞에 월드 아이템(`PickupComponent`)으로 놓인다. 장비 컴포넌트가 먼저 사라지거나 끝나면 화면이 스스로 닫힙니다(`WeakRef`).
     */
    REFLECT( Abstract )
    class SW_GAME_API InventoryScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        static constexpr const utf8* kGridName      = "Grid";
        static constexpr const utf8* kEquipmentName = "Equipment";
        static constexpr const utf8* kActionsName   = "Actions";
        static constexpr int32       kNoSlot        = InventoryCommand::kNoSlot;

        InventoryScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~InventoryScreen() override;

        /** @brief 문서 @p documentPath 로 화면을 열고 장비 컴포넌트 @p character 를 겁니다. 문서를 열지 못하거나 컴포넌트가 시작 전이면 무효 핸들입니다. */
        [[nodiscard]] static UIScreenHandle open( UISubsystem& ui, string_view documentPath, CharacterEquipmentComponent& character );

        bool onCommand( const hashed_string& command, Widget& source ) override;
        /** @brief 동작 메뉴가 열려 있으면 닫고, 집은 것이 있으면 놓고, 아니면 화면을 닫습니다. */
        bool onBack() override;
        /** @brief `UI.ContextMenu` 는 포커스 칸의 동작 메뉴를 엽니다. */
        bool onUnhandledAction( const hashed_string& action ) override;
        /** @brief 가방 · 장비가 바뀌었으면 칸을 다시 그리고, 길게 누르기를 셉니다. */
        void onTick( float32 deltaSeconds ) override;

        // ---- 칸 단추(`InventorySlotWidget`)가 부른다 ----
        void onSlotPressed( int32 bagSlot );
        /** @brief 누른 칸을 @p position(UI 단위)에서 뗐습니다. 그 자리가 다른 칸이면 옮깁니다. */
        void onSlotReleased( int32 bagSlot, const float2& position );
        void onSlotSecondary( int32 bagSlot );

        int32                  getHeldSlot() const { return _heldSlot; }
        int32                  getMenuSlot() const { return _menuSlot; }
        InventoryCommandResult getLastResult() const { return _lastResult; }
        const DevCounter&      getCommandCount() const { return _commandCount; } ///< 감시 값만 읽는 개발 전용 칸(배포는 0)
        const hashed_string&   getFilter() const { return _filter; }

    private:
        /** @brief 명령을 적용하고 결과 글을 보입니다. 버린 조각은 캐릭터 앞에 놓습니다. */
        InventoryCommandResult run( const InventoryCommand& command );
        void                   onSlotActivated( int32 bagSlot );
        void                   openActions( int32 bagSlot );
        void                   closeActions();
        void                   buildWidgets();
        void                   refresh();
        void                   refreshDetails();
        void                   setStatus( const string& text );
        void                   cycleFilter();
        /** @brief @p position 아래의 칸 번호입니다. 없으면 `kNoSlot` 입니다. */
        int32 findSlotAt( const float2& position ) const;
        /** @brief 수량 대화 상자의 답(나누기 · 버리기)입니다. 화면이 남아 있으면 명령을 냅니다. */
        static void onQuantityChosen( UISubsystem& ui, UIScreenHandle screen, InventoryCommand command, ConfirmDialogResult result, int32 count );
        /** @brief 분해 확인의 답입니다. 화면이 남아 있고 확인했으면 명령을 냅니다. */
        static void onConfirmed( UISubsystem& ui, UIScreenHandle screen, InventoryCommand command, ConfirmDialogResult result );
        /** @brief 동작 메뉴의 끼우기 · 빼기 · 강화 · 분해 단추를 지금 대상에 맞춰 켜고 끕니다. */
        void enableWorkshopActions();
        /** @brief 메뉴를 연 칸의 부옵션에서 남길 앞줄 수입니다(`_lockChoice` 를 붙은 줄 · 정의의 줄 수 안으로 돌린다). */
        int32 findChosenLock() const;
        /** @brief 메뉴를 연 칸의 진화 분기 가운데 고른 것입니다. 진화할 수 없으면 빈 이름입니다. */
        hashed_string findChosenForm() const;

    private:
        vector<InventorySlotWidget*>         _listSlotWidget; ///< 가방 칸 순서(트리가 소유)
        WeakRef<CharacterEquipmentComponent> _character;      ///< 장비 컴포넌트(씬 소유) — 먼저 사라지면 화면이 닫힌다
        hashed_string                        _filter;         ///< 거르는 분류(비면 모두)
        float32                              _pressSeconds;   ///< 지금 누른 칸을 누른 시간(길게 누르기)
        int32                                _pressedSlot;    ///< 포인터로 누른 칸
        int32                                _heldSlot;       ///< 집은 칸(놓을 곳을 기다린다)
        int32                                _menuSlot;       ///< 동작 메뉴가 열린 칸
        int32                                _gemSlot;        ///< 메뉴를 열 때 집고 있던 칸(끼울 것). 없으면 `kNoSlot`
        int32                                _formChoice;     ///< 고른 진화 분기 번호(`ActNextForm`)
        int32                                _lockChoice;     ///< 누른 횟수(`ActNextLock`)
        uint32                               _shownBagRevision;
        uint32                               _shownEquipmentRevision;
        DevCounter                           _commandCount; ///< 낸 명령 수(성공 · 실패 모두 — 감시 값)
        InventoryCommandResult               _lastResult;
        uint8                                _bLongPressFired; ///< 길게 누르기가 메뉴를 열었다 — 이어 오는 클릭을 버린다
        uint8                                _bBuilt;
        InventoryViewModel                   _viewModel; ///< 문서가 바인딩으로 읽는 글(`{bind:…}`) — 화면이 위젯 이름으로 찾아 쓰지 않는다
    };
} // namespace sw
