/**
 * @file RadialWheelComponent.cpp
 * @brief 조작 캐릭터의 휠 화면(퀵슬롯 휠)을 여는 클라이언트 컴포넌트입니다. 버튼 이름을 적으면 폰의 그 버튼으로, 개발 명령으로도 엽니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/Wheel/RadialMenuScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RadialWheelComponent
     * @brief 같은 오브젝트의 `QuickSlotComponent` 지금 쪽 8 칸을 휠로 보이고, 고른 칸을 씁니다. 폰 아날로그(마우스 휠)로 쪽을 넘깁니다.
     */
    REFLECT( Category = "UI", DisplayName = "Radial Wheel", Tooltip = "Opens the quick slot wheel of the character on this object" )
    class RadialWheelComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( RadialWheelComponent );

        explicit RadialWheelComponent( GameObject& owner );
        ~RadialWheelComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 퀵슬롯 휠을 엽니다. 휠이 이미 열렸거나 퀵슬롯이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool openQuickWheel();

    private:
        /** @brief 이번 틱의 버튼 · 휠 입력을 적용합니다(틱 뒤). */
        void applyInput();
        /** @brief 열린 휠의 칸 @p index 를 고릅니다(휠 화면이 부른다). */
        void selectWheel( int32 index );

    private:
        PROPERTY( Category = "UI", DisplayName = "Wheel Document" )
        AssetRef<UIDocumentAsset> _wheelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Wheel Button", Tooltip = "Pawn button that opens the quick slot wheel (empty: none)" )
        hashed_string _wheelButton{};
        PROPERTY( Category = "Input", DisplayName = "Page Analog", Tooltip = "Pawn analog that cycles the quick slot page (empty: none)" )
        hashed_string _pageAnalog{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
        PROPERTY( NoSave )
        optional<int32> _pageIndex;
    };

    RadialWheelComponent::RadialWheelComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _pageIndex{}
    {
        setCanEverTick( true );
    }

    RadialWheelComponent::~RadialWheelComponent() = default;

    void RadialWheelComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( _pageAnalog.empty() == false && pPawn != nullptr )
            _pageIndex = pPawn->findAnalog( _pageAnalog );
        setCanEverTick( PawnComponent::findOwnerButton( *this, _wheelButton ).has_value() || _pageIndex.has_value() );
    }

    void RadialWheelComponent::onEndPlay()
    {
        _screen.reset();
        Component::onEndPlay();
    }

    void RadialWheelComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        const bool bScrolled = _pageIndex.has_value() && pPawn->getIntent()._arrAnalog[*_pageIndex] != 0.0f;
        if ( bScrolled == false && pPawn->wasNamedButtonTriggered( _wheelButton ) == false )
            return;
        // 화면을 열고 퀵슬롯을 고치는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( RadialWheelComponent& component, GameObjectManager& )
        { component.applyInput(); } );
    }

    void RadialWheelComponent::applyInput()
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        if ( pPawn->wasNamedButtonTriggered( _wheelButton ) )
            (void)openQuickWheel();
        const float32             scroll     = _pageIndex.has_value() ? pPawn->getIntent()._arrAnalog[*_pageIndex] : 0.0f;
        QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        // 휠을 위로 굴리면 앞 쪽이다(복셀 핫바의 휠 방향과 같다).
        if ( scroll != 0.0f && pQuickSlot != nullptr )
            pQuickSlot->cyclePage( scroll > 0.0f ? -1 : 1 );
    }

    bool RadialWheelComponent::openQuickWheel()
    {
        UISubsystem*                    pUI        = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        const bool                      bCanOpen   = pUI != nullptr && pQuickSlot != nullptr;
        if ( bCanOpen == false || _screen.find() != nullptr )
            return false;
        vector<string> listLabel;
        for ( int32 local = 0; local < QuickSlotBar::kSlotsPerPage; ++local )
        {
            const QuickSlotEntry entry = pQuickSlot->getBar().getEntry( pQuickSlot->getBar().toSlotIndex( local ) );
            listLabel.push_back( entry.isEmpty() ? string( "-" ) : string( entry._entryID.c_str() ) );
        }
        _screen = RadialMenuScreen::openOwned<&RadialWheelComponent::selectWheel>( *pUI, _wheelDocument.path(), listLabel, *this );
        return _screen.isHeld();
    }

    void RadialWheelComponent::selectWheel( int32 index )
    {
        QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        if ( pQuickSlot != nullptr )
            (void)pQuickSlot->useSlot( index );
    }
} // namespace sw

#include "RadialWheelComponent.cpp.gen.inl"
