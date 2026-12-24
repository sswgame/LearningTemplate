/**
 * @file SceneLinkViewComponent.h
 * @brief 링크 너머를 문 사각형 · 상자 경계의 옆면에 보여 주는 캡처 카메라를 놓습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Visual/CameraWindowView.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/ObjectFwd.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SceneLinkComponent;

    /** @brief 상자 경계에서 화면을 둔 옆면입니다(링크 로컬 축). 사각형 링크는 읽지 않습니다. */
    ENUM()
    enum class SceneLinkViewFace : uint8
    {
        Front = 0, ///< +Z
        Back,      ///< -Z
        Right,     ///< +X
        Left,      ///< -X
    };

    /**
     * @class SceneLinkViewComponent
     * @brief 캡처 카메라 오브젝트에 붙습니다. 게임 카메라의 눈을 링크 변환(순간 이동과 같은 값)으로 옮긴 자리에서 출구 사각형을 창으로 보게 합니다.
     * @details 언리얼 포털 · 유니티 HDRP Portal 의 `SceneCapture` 방식입니다. 화면 오브젝트는 링크 자리에 놓은 내장 도형 "Sprite"(크기는 링크의 `Half Extents` 두 배)이고
     *          카메라의 렌더 텍스처를 뒤집지 않고 읽습니다. 렌더 텍스처의 비는 링크 사각형과 같아야 합니다. 카메라와 화면 오브젝트는 `_bActive="false"` 로 저작하고
     *          `SceneLinkSubsystem` 이 링크가 열린 동안만 켭니다. 화면 메시는 `_bRenderInCapture` 를 끕니다.
     *
     *          상자 경계는 옆면마다 카메라 · 화면 · 렌더 텍스처를 하나씩 두고 `Face` 로 면을 고릅니다. 평면 창이라 화면 좌표 셰이더 없이 같은 투영을 씁니다.
     *          shortcut: 윗면 · 아랫면은 없다. 위에서 들여다보는 상자가 생기면 면을 더한다.
     *
     *          shortcut: 재귀 없이 한 겹이고 건너편은 보는 쪽의 해 · 하늘로 비친다. 세계별 환경이 필요하면 뷰마다 환경을 두는 렌더러 작업이다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Scene Link View", Tooltip = "Places this capture camera so that a quad on the link shows what is beyond it" )
    class SW_API SceneLinkViewComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SceneLinkViewComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 게임 카메라를 옮기는 컴포넌트가 앞 그룹에서 돈 뒤에 본다

        explicit SceneLinkViewComponent( GameObject& owner );
        ~SceneLinkViewComponent() override = default;

        /** @brief 게임 카메라의 눈에 맞춰 캡처 카메라를 놓습니다. */
        void onTick( TickContext& context ) override;

        /**
         * @brief 보는 눈 @p viewerEye 에서 @p link 너머를 볼 카메라를 구합니다(테스트가 직접 부릅니다). @p face 는 상자 경계의 옆면입니다.
         * @return 출구가 없거나, 눈이 문 뒤(상자는 그 면 안쪽)에 있으면 값이 없다
         */
        static optional<CameraWindowView> computeView( const SceneLinkComponent& link, const float3& viewerEye, SceneLinkViewFace face = SceneLinkViewFace::Front );

        /** @brief 링크가 열려 카메라와 화면을 켠 상태면 true 입니다. */
        bool isShown() const { return _bShown == SW_TRUE; }

    private:
        friend class SceneLinkSubsystem; ///< 링크 상태를 보고 켠다

        PROPERTY( Category = "Link", DisplayName = "Link Object", Tooltip = "Object with the rectangle Scene Link this view looks through" )
        GameObjectHandle _linkObject{};
        PROPERTY( Category = "Link", DisplayName = "Screen Object", Tooltip = "Quad on the link that draws this camera's render texture" )
        GameObjectHandle _screenObject{};
        PROPERTY( Category = "Link", DisplayName = "Face", Tooltip = "Side of a box link that carries the screen" )
        SceneLinkViewFace _face{ SceneLinkViewFace::Front };
        PROPERTY( Transient, ReadOnly )
        uint8 _bShown : 1;
    };
} // namespace sw
