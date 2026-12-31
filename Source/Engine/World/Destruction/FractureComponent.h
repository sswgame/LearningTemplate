/**
 * @file FractureComponent.h
 * @brief 3D 파괴 가능 메시입니다. 오브젝트의 메시 옆 `.fracture`(모델 임포트가 쿠킹한 조각)를 Jolt 바디와 스킨드 조각 메시로 부숩니다. 동작은 `FractureBaseComponent` 에 있습니다.
 * @details 오브젝트는 다음처럼 구성한다. 온전할 때 그릴 `MeshComponent`(`.mesh`), 충돌용 `RigidBodyComponent`(벽은 Static, 상자는 Dynamic), 그리고 이 컴포넌트다.
 *          파쇄 경로를 비우면 오브젝트 메시의 `_meshID`(`a/b.mesh`)에서 `a/b.fracture` 를 찾는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Destruction/FractureBaseComponent.h"
#include "Engine/World/Navigation/Scene/NavGeometryContribution.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct FractureAsset;
    class FractureComponent;
    class SceneNavigationSubsystem;

    REFLECT( Category = "Physics", DisplayName = "Fracture", Tooltip = "Pre-fractured destructible mesh (.fracture): breaks into physics pieces under damage", Meta = "Icon=Fracture" )
    class SW_API FractureComponent : public FractureBaseComponent
    {
    public:
        REFLECT_BODY();

        explicit FractureComponent( GameObject& owner );
        ~FractureComponent() override = default;

        /** @brief 내비 기하 계약(`INavGeometrySource`, 포트가 넘긴다)입니다. 온전하면 false 라 기본 규칙(메시, 강체)으로 모읍니다. */
        [[nodiscard]] bool shouldOverrideOwnerGeometry() const { return isFractured(); }
        /**
         * @brief 쪼갠 뒤 붙어 있는 조각의 삼각형만 냅니다. 떨어진 덩어리와 파편은 움직이므로 넣지 않습니다.
         *        붙은 조각이 바뀌면 `onAnchoredShapeChanged` 가 그 경계의 타일을 다시 베이크하게 합니다.
         */
        void collectNavGeometry( NavMeshGeometry& outGeometry, uint8 area ) const;

    protected:
        bool                            uses2DPhysics() const override { return false; }
        shared_ptr<const FractureAsset> loadFracture() override;
        void                            requestFracture( AssetReadySet& inoutLoads ) const override;
        bool                            isFractureStale() const override;
        void                            onAnchoredShapeChanged() override;
        void                            onRegister( GameObjectManager& manager ) override;
        void                            onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 현재 쓰는(또는 쓸) 경로를 반환합니다. 비었으면 오브젝트 메시 옆 경로입니다. 없으면 빈 문자열입니다. */
        string resolveFracturePath() const;

    private:
        PROPERTY( Category = "Fracture", DisplayName = "Fracture Asset", Tooltip = "The .fracture asset; empty uses the one beside the object's .mesh" )
        AssetRef<FractureAsset> _fracturePath;
        PROPERTY( Interface = INavGeometrySource )
        NavGeometrySourcePort<FractureComponent> _navGeometryPort{ *this };
        SceneNavigationSubsystem*                _pSceneNavigation; ///< 붙은 조각이 바뀐 자리를 알릴 씬의 내비게이션이다(등록하는 동안만 유효하다).
        PROPERTY( NoSave )
        AssetReloadWatch<FractureAsset> _fractureReload; ///< 받았을 때의 `SharedAssetCache<FractureAsset>::getReloadCount` 다(핫 리로드 판정에 쓴다).
    };
} // namespace sw
