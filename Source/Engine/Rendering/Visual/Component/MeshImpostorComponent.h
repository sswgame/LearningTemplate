/**
 * @file MeshImpostorComponent.h
 * @brief 같은 오브젝트의 메시를 화면에서 작아지면 임포스터 카드로 바꿔 그립니다 — 메시 LOD 사슬의 마지막 단계입니다(언리얼 Impostor LOD 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MeshImpostorComponent
     * @brief 오브젝트의 첫 `MeshComponent` 가 대상입니다. 메시에 임포스터가 없으면(임포트 규칙에 `impostor` 가 없다) 원래 메시를 계속 그립니다.
     * @details 판정과 카드 · 머티리얼은 `MeshLODSubsystem` 이 게임 스레드에서 합니다((메시, 색)마다 하나를 나눠 써 배치가 유지된다). 스킨 · 구간 메시는 대상이 아닙니다.
     */
    REFLECT( Category = "Rendering", DisplayName = "Mesh Impostor", Tooltip = "Draws the object's mesh as an impostor card once it is small on screen" )
    class SW_API MeshImpostorComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( MeshImpostorComponent );

        explicit MeshImpostorComponent( GameObject& owner );
        ~MeshImpostorComponent() override = default;

        /** @brief 풀 반환: 대리 그림을 걷고 색을 흰색으로 돌립니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /** @brief 카드에 곱할 색입니다(팀 색). 원래 메시에 색을 주는 쪽이 함께 줍니다. */
        void          setTint( const SRGBColor& tint ) { _tint = tint.toLinear(); }
        const float4& getTint() const { return _tint; }
        /** @brief 임포스터로 바꾸는 화면 크기(경계 구 반지름의 NDC 크기)입니다. 0 이면 끈 것입니다. */
        float32 getScreenSize() const { return _screenSize; }
        bool    isShowingImpostor() const { return _bShowingImpostor == SW_TRUE; }
        /** @brief `MeshLODSubsystem` 이 지금 상태를 적습니다. */
        void setShowingImpostor( bool bShowing ) { _bShowingImpostor = bShowing ? SW_TRUE : SW_FALSE; }

        /** @brief 지금 임포스터로 그리는 수입니다. 컴포넌트가 하나도 없으면 값이 없어 감시 값이 실패합니다(빈 측정으로 통과하지 않는다). */
        FUNCTION( Watch = "Impostor.ShownCount", Tooltip = "Meshes of the scene currently drawn as impostor cards" )
        static optional<float32> findShownCount();

    private:
        PROPERTY( Category = "Impostor", DisplayName = "Screen Size", Tooltip = "Switch to the impostor below this screen size (bounding radius in NDC); 0 disables it", Min = 0.0, Max = 1.0 )
        float32 _screenSize{ 0.03f };
        PROPERTY( Transient )
        float4 _tint{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Transient )
        uint8 _bShowingImpostor : 1;
    };
} // namespace sw
