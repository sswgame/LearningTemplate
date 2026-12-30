/**
 * @file SceneLinkStraddleComponent.h
 * @brief 문에 걸친 몸을 건너편에도 그립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/ObjectFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SceneLinkComponent;
    struct SceneLinkTransform;

    /**
     * @class SceneLinkStraddleComponent
     * @brief 몸이 열린 사각형 링크에 걸친 동안 링크 변환 자리에 그림만의 사본(메시 하나, 물리 · 감각 없음)을 둡니다.
     * @details 언리얼 포털의 복제 메시 방식입니다. 출구 면 앞쪽은 링크 뷰 카메라의 근평면이 잘라 내고, 입구 쪽에서 넘어간 부분은 문 화면이 깊이로 가립니다.
     *          판정 · 갱신은 `SceneLinkSubsystem` 이 틱 밖에서 합니다.
     *
     *          shortcut: 자르기 평면이 없어 벽 없이 선 문을 옆 · 뒤에서 보면 사본 전체가 보이고, 자식 오브젝트의 메시(장비)는 옮기지 않는다.
     *          그런 문이나 장비를 든 몸이 필요해지면 머티리얼 자르기 평면과 하위 메시 순회를 더한다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Scene Link Straddle", Tooltip = "Draws a copy of this body on the far side while it stands in an open link" )
    class SW_API SceneLinkStraddleComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SceneLinkStraddleComponent );

        explicit SceneLinkStraddleComponent( GameObject& owner );
        ~SceneLinkStraddleComponent() override = default;

        void onEndPlay() override;

        /** @brief @p position 이 @p link 사각형 안에서 문 면과 @p halfDepth 안에 있으면 true 입니다. */
        [[nodiscard]] static bool isAcrossDoor( const SceneLinkComponent& link, const float3& position, float32 halfDepth );
        /** @brief 사본을 @p through 자리에 맞춰 켭니다(게임 스레드, 틱 밖). */
        void showCopy( GameObjectManager& manager, const SceneLinkTransform& through );
        /** @brief 사본을 끕니다. */
        void hideCopy( GameObjectManager& manager );

        float32 getHalfDepth() const { return _halfDepth; }

    private:
        PROPERTY( Category = "Link", DisplayName = "Half Depth", Tooltip = "Half thickness of the body along the door normal", Min = 0.0, Units = m )
        float32 _halfDepth{ 0.5f };
        PROPERTY( NoSave, ReadOnly )
        uint8 _bMirrored : 1;
        PROPERTY( NoSave )
        GameObjectHandle _copy{};
    };
} // namespace sw
