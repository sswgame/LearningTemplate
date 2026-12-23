/**
 * @file RadialMenuScreen.h
 * @brief 원 둘레에 단추를 놓는 휠 화면입니다(패드 휠 · 핑 휠). 위쪽이 0 번이고 시계 방향입니다(위쳐 3 · 발더스 게이트 3 의 휠 메뉴 자리).
 * @details 고르기는 엔진의 방향 포커스 이동(패드 십자 · 왼쪽 스틱)과 확인 단추, 마우스 누름이 같은 길이다. 고르면 주인 컴포넌트의 `selectWheel` 을 부르고 닫는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/WeakRef.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Screen/UIScreen.h"

namespace sw
{
    class RadialWheelComponent;
    class UISubsystem;

    /**
     * @class RadialMenuScreen
     * @brief 문서의 `Ring` 패널에 이름표 단추를 원으로 짓는 화면입니다. 단추 이름은 `Wheel<번호>`, 명령은 `Wheel` 입니다.
     */
    class SW_GAME_API RadialMenuScreen : public UIScreen
    {
    public:
        static constexpr const utf8* kRingName = "Ring";

        RadialMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~RadialMenuScreen() override;

        /** @brief 문서 @p documentPath 로 휠을 열고 @p listLabel 만큼 단추를 짓습니다. 열지 못하면 무효 핸들입니다. */
        static UIScreenHandle open( UISubsystem& ui, string_view documentPath, RadialWheelComponent& owner, const vector<string>& listLabel );
        /** @brief 칸 @p index(전체 @p count 칸)의 원 위 자리입니다(중심 기준, 반지름 @p radius, 위쪽에서 시계 방향). */
        static float2 computeSlotOffset( int32 index, int32 count, float32 radius );

        bool onCommand( const hashed_string& command, Widget& source ) override;

    private:
        [[nodiscard]] bool buildWidgets( const vector<string>& listLabel );

    private:
        WeakRef<RadialWheelComponent> _owner;
        vector<const Widget*>         _listButton; ///< 번호 순서. 위젯 트리가 소유한다
    };
} // namespace sw
