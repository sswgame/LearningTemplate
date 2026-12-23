/**
 * @file NavMeshModifierComponent.h
 * @brief 베이크에서 이 오브젝트(와 자식)의 기하를 빼거나 영역을 바꿉니다 — 유니티 `NavMeshModifier` 의 자리입니다.
 * @details 가장 가까운 조상의 수정자가 이깁니다. 영역 이름은 내비게이션 표(`NavMeshSettings::_listArea`)의 이름이다. 모르는 이름은 저작 검증이 오류로 알리고,
 *          베이크는 오류를 남기고 그 기하를 빼고 굽습니다. 바꾸면(속성 · 켜기 · 끄기) 그 오브젝트와 자손 자리의 타일을 다시 베이크합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
} // namespace sw

namespace sw
{
    /** @class NavMeshModifierComponent @brief 파일 머리말 참고. */
    REFLECT( Category = "Navigation", DisplayName = "NavMesh Modifier", Tooltip = "Leaves this object out of the navmesh bake or gives its geometry an area", Meta = "Icon=Navigation, IconColor=Navigation" )
    class SW_API NavMeshModifierComponent : public Component
    {
    public:
        REFLECT_BODY();

        /** @brief 풀 반환: 영역 표시는 데이터뿐이라 되돌릴 실행 상태가 없습니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override { return SpawnStateReset::Reset; }

        explicit NavMeshModifierComponent( GameObject& owner )
            : Component{ owner }
            , _bIgnoreFromBuild{ SW_FALSE }
        {
        }
        ~NavMeshModifierComponent() override = default;

        void onPropertyChanged( hashed_string propertyName ) override;

        bool                 isIgnoredFromBuild() const { return _bIgnoreFromBuild; }
        void                 setIgnoreFromBuild( bool bIgnore );
        const hashed_string& getAreaName() const { return _areaName; }
        void                 setAreaName( const hashed_string& areaName );

    private:
        /** @brief 이 오브젝트와 자손 자리의 타일을 다시 베이크하게 합니다(수정자는 자식 계층까지 바꾼다). */
        void invalidateHierarchyArea();

    private:
        PROPERTY( Category = "Modifier", DisplayName = "Area", Tooltip = "Navigation area of this object's geometry (empty = keep)", NameSource = NavArea )
        hashed_string _areaName{};
        PROPERTY( Category = "Modifier", DisplayName = "Ignore From Build", Tooltip = "Leave this object and its children out of the bake" )
        uint8 _bIgnoreFromBuild : 1;
    };
} // namespace sw
