/**
 * @file MeshSectionComponent.h
 * @brief 같은 오브젝트의 주 메시 컴포넌트가 그리는 메시 객체의 한 구간을 자기 머티리얼로 그립니다(언리얼 Skeletal Mesh 의 Section 머티리얼, 유니티 SubMesh 의 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MeshSectionComponent
     * @brief 주 메시 컴포넌트(같은 오브젝트에서 구간 컴포넌트가 아닌 첫 `MeshComponent` — 보통 `SkeletalMeshComponent`)의 메시를 그대로 빌려 구간(`_sectionName`) 하나를 그립니다.
     * @details 메시 객체가 같아서 스킨 · 모프 결과도 한 벌이다(구간마다 스키닝하지 않는다). 포즈 · 얼굴 리그 · 후처리 리그는 주 컴포넌트에 붙는다.
     *          자기 `_meshID` 는 쓰지 않는다. 주 컴포넌트가 메시를 바꾸면(군중 · VAT · 다시 읽기) 그쪽이 알려 다시 빌린다(`MeshComponent::notifyMeshFollowers`).
     *          주 컴포넌트가 없으면 아무것도 그리지 않고 해석할 때 오류를 남긴다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Mesh Section", Tooltip = "Draws one section of the object's main mesh with its own material", Meta = "Icon=Cube" )
    class SW_API MeshSectionComponent : public MeshComponent
    {
    public:
        REFLECT_BODY();
        explicit MeshSectionComponent( GameObject& owner )
            : MeshComponent{ owner }
        {
        }
        ~MeshSectionComponent() override = default;

        /** @brief 머티리얼을 잡고 주 컴포넌트의 메시를 빌립니다(자기 `_meshID` 는 해석하지 않는다). */
        void resolveRenderAssets() override;
        /** @brief 주 컴포넌트의 지금 메시를 빌립니다. 주 컴포넌트가 없으면 메시 없이 두고 오류를 남깁니다. */
        void followSourceMesh();
        /** @brief 이 구간이 따르는 주 메시 컴포넌트입니다. 없으면 nullptr 입니다. */
        MeshComponent* findSourceMeshComponent() const;
        /** @brief 따르는 주 메시 컴포넌트의 스킨 칸입니다 — 구간은 주 메시와 같은 스킨 결과를 그린다. 주 메시가 없으면 무효입니다. */
        uint32 getSkinSlot() const override;
        /**
         * @brief 따르는 주 메시 컴포넌트의 바운드 반지름입니다 — 같은 메시 · 같은 스킨 결과를 그리므로 주 메시가 포즈 여유(`MeshLODSettings::_skinnedBoundsScale`)를 넣은 경계를 그대로 쓴다.
         * @details 언리얼 `bUseBoundsFromLeaderPoseComponent` 자리. 자기 값을 쓰면 스킨 구간이 바인드 포즈 경계로 컬링되어 IK 로 뻗은 팔이 잘린다. 주 메시가 없으면 자기 값이다.
         */
        float32 getBoundsRadius() const override;
    };
} // namespace sw
