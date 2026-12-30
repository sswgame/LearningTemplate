/**
 * @file NavBoxSourceTestComponent.h
 * @brief 오브젝트의 기하 대신 축 상자들을 내는 컴포넌트입니다(`INavGeometrySource` 포트). 내비 베이크 테스트들이 씁니다. 개발 구성만 코드젠하고 "Add Component" 메뉴에 나오지 않습니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/Scene/NavGeometryContribution.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief 축 상자 하나(월드 자리 · 반 크기)입니다. */
    struct NavTestBox
    {
        float3 _center{};
        float3 _halfExtents{};
    };

    /** @brief 상자들을 그 오브젝트의 기하로 냅니다. 상자는 단 때의 월드 자리이고, 오브젝트가 옮겨지면(원점 이동) 함께 옮깁니다. */
    REFLECT( HideInMenu )
    class SW_API NavBoxSourceTestComponent final : public Component
    {
    public:
        REFLECT_BODY();

        explicit NavBoxSourceTestComponent( GameObject& owner )
            : Component{ owner }
            , _listBox{}
            , _startPosition{}
        {
        }

        /** @brief @p pObject 에 상자들(@p listBox)을 내는 컴포넌트를 답니다. */
        static void attach( GameObject* pObject, vector<NavTestBox> listBox )
        {
            NavBoxSourceTestComponent* pSource = pObject != nullptr ? pObject->addComponent<NavBoxSourceTestComponent>() : nullptr;
            SW_EXPECT_NOT_NULL( pSource );
            if ( pSource == nullptr )
                return;
            pSource->_listBox       = std::move( listBox );
            pSource->_startPosition = pSource->getOwnerPosition();
        }

        /** @brief 상자들을 @p outGeometry 에 더합니다(컴포넌트 없이 기하만 지을 때도 씁니다). */
        static void addBoxes( const vector<NavTestBox>& listBox, uint8 area, NavMeshGeometry& outGeometry )
        {
            for ( const NavTestBox& box : listBox )
            {
                SW_EXPECT_TRUE( outGeometry.addBox( box._halfExtents, float4x4::makeTranslation( box._center ), area ) );
            }
        }

        [[nodiscard]] bool shouldOverrideOwnerGeometry() const { return true; }

        void collectNavGeometry( NavMeshGeometry& outGeometry, uint8 area ) const
        {
            const float3       moved     = getOwnerPosition() - _startPosition;
            vector<NavTestBox> listMoved = _listBox;
            for ( NavTestBox& box : listMoved )
            {
                box._center = box._center + moved;
            }
            addBoxes( listMoved, area, outGeometry );
        }

    private:
        float3 getOwnerPosition() const
        {
            const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
            return pScene != nullptr ? pScene->getWorldPosition() : float3{};
        }

    private:
        PROPERTY( Interface = INavGeometrySource )
        NavGeometrySourcePort<NavBoxSourceTestComponent> _navGeometryPort{ *this };
        PROPERTY( NoSave )
        vector<NavTestBox> _listBox;
        PROPERTY( NoSave )
        float3 _startPosition; ///< 단 때의 오브젝트 월드 자리
    };
} // namespace sw
