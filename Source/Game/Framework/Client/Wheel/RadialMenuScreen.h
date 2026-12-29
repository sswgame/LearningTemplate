/**
 * @file RadialMenuScreen.h
 * @brief 원 둘레에 단추를 놓는 휠 화면입니다(패드 휠 · 핑 휠). 위쪽이 0 번이고 시계 방향입니다(위쳐 3 · 발더스 게이트 3 의 휠 메뉴 자리).
 * @details 고르기는 오른쪽 스틱 방향(GTA V 의 무기 휠), 엔진의 방향 포커스 이동(패드 십자 · 왼쪽 스틱), 확인 단추, 마우스 누름이다. 고르면 연 쪽이 준 함수를 부르고 닫는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class UISubsystem;

    /**
     * @class RadialMenuScreen
     * @brief 문서의 `Ring` 패널에 이름표 단추를 원으로 짓는 화면입니다. 단추 이름은 `Wheel<번호>`, 명령은 `PickSlot` 입니다.
     */
    REFLECT( Abstract )
    class SW_GAME_API RadialMenuScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        static constexpr const utf8* kRingName = "Ring";

        /** @brief 고른 칸 번호를 받습니다. 연 쪽이 먼저 사라질 수 있으면 약한 참조를 담아 넘깁니다. */
        using SelectDelegate = Delegate<void( int32 )>;

        RadialMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~RadialMenuScreen() override;

        /**
         * @brief 문서 @p documentPath 로 휠을 열고 @p listLabel 만큼 단추를 지어 쥔 값을 돌려줍니다. 고른 칸 번호는 @p owner 의 @p kSelect 가 받습니다. 열지 못하면 빈 값입니다.
         * @details 돌려받은 값은 @p owner 의 멤버에 둡니다(화면이 주인보다 오래 살지 않아 주인을 그대로 붙인다).
         */
        template <auto kSelect, typename TOwner>
        [[nodiscard]] static UIOwnedScreen openOwned( UISubsystem& ui, string_view documentPath, const vector<string>& listLabel, TOwner& owner )
        {
            const SelectDelegate onSelect = SW_DELEGATE_METHOD( SelectDelegate, kSelect, &owner );
            return UIOwnedScreen( ui, open( ui, documentPath, listLabel, onSelect ) );
        }

        /** @brief 화면 명령(`UIScreen::runCommand`)입니다. 누른 칸 단추(`getCommandSource`)의 번호를 연 쪽에 알리고 닫습니다. */
        FUNCTION( Category = "Radial Menu Command", Tooltip = "Pick the pressed slot and close" )
        void pickSlot();
        void onTick( float32 deltaSeconds ) override;

    private:
        friend struct RadialMenuScreenTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief `openOwned` 의 몸통입니다. 열지 못하면 무효 핸들입니다. */
        static UIScreenHandle open( UISubsystem& ui, string_view documentPath, const vector<string>& listLabel, const SelectDelegate& onSelect );
        [[nodiscard]] bool    populateWidgets( const vector<string>& listLabel );
        /** @brief 칸 @p index(전체 @p count 칸)의 원 위 자리입니다(중심 기준, 반지름 @p radius, 위쪽에서 시계 방향). */
        static float2 computeSlotOffset( int32 index, int32 count, float32 radius );
        /** @brief 스틱 @p stick(위가 +)이 가리키는 칸입니다. 기울기가 @p deadZone 이하이거나 칸이 없으면 빈 값입니다. */
        static optional<int32> findStickSlot( const float2& stick, int32 count, float32 deadZone );

    private:
        SelectDelegate        _onSelect;
        vector<const Widget*> _listButton; ///< 번호 순서. 위젯 트리가 소유한다
    };
} // namespace sw
