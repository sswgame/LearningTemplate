/**
 * @file RadialWheelComponent.h
 * @brief 조작 캐릭터의 휠 화면(퀵슬롯 휠)을 여는 클라이언트 컴포넌트입니다. 버튼 이름을 적으면 폰의 그 버튼으로, 개발 명령으로도 엽니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RadialWheelComponent
     * @brief 같은 오브젝트의 `QuickSlotComponent` 지금 쪽 8 칸을 휠로 보이고, 고른 칸을 씁니다. 폰 아날로그(마우스 휠)로 쪽을 넘깁니다.
     */
    REFLECT( Category = "UI", DisplayName = "Radial Wheel", Tooltip = "Opens the quick slot wheel of the character on this object" )
    class SW_GAME_API RadialWheelComponent : public Component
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
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openQuickWheel();
        /** @brief 열린 휠의 칸 @p index 를 고릅니다(휠 화면이 부른다). */
        void selectWheel( int32 index );

    private:
        /** @brief 이번 틱의 버튼 · 휠 입력을 적용합니다(틱 뒤). */
        void applyInput();

    private:
        PROPERTY( Category = "UI", DisplayName = "Wheel Document" )
        AssetRef<UIDocumentAsset> _wheelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Wheel Button", Tooltip = "Pawn button that opens the quick slot wheel (empty: none)" )
        hashed_string _wheelButton{};
        PROPERTY( Category = "Input", DisplayName = "Page Analog", Tooltip = "Pawn analog that cycles the quick slot page (empty: none)" )
        hashed_string _pageAnalog{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        optional<int32> _wheelIndex;
        PROPERTY( Transient )
        optional<int32> _pageIndex;
    };
} // namespace sw
