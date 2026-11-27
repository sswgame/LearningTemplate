/**
 * @file HousingPlotComponentValidation.cpp
 * @brief `HousingPlotComponent` 의 맵 검사(`REFLECT( Validate )`)입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "GameFramework/Kits/Feature/World/Housing/Component/HousingNetSessionComponent.h"
#include "GameFramework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"
#include "GameFramework/Runtime/Foundation/Save/StatefulComponentRegistrar.h"

namespace sw
{
    namespace
    {
        struct HousingPlotComponentValidationInternal
        {
            /** @brief 부지 둘이 칸 경계에서 맞닿는 것은 겹침이 아니다(m, 맵 검사 `validatePlot`). */
            static constexpr float32 kTouchEpsilon = 1.0e-3f;
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // 에디터 저작 검증(맵 검사)
    // ------------------------------------------------------------------------------
    void HousingPlotComponent::validatePlot( ValidationContext& context ) const
    {
        using Internal = HousingPlotComponentValidationInternal;
        if ( _ghostPlaceablePrefab.empty() || _ghostBlockedPrefab.empty() )
            context.addError( "both ghost prefabs are required" );
        if ( _partCatalog.empty() )
        {
            context.addError( "no part catalog" );
            return;
        }
        const shared_ptr<const HousingPartCatalog> pCatalog = _partCatalog.acquire().snapshot();
        if ( pCatalog == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "part catalog '%#' cannot be loaded", _partCatalog.path() );
            context.addError( textBuilder.view() );
            return;
        }
        // 스냅 지점 · 판: 카탈로그 읽기와 같은 검사다(읽기를 지난 카탈로그는 비어 있다 — 핫 리로드 전 편집 사본을 보는 길이 같다).
        vector<string> listProblem;
        for ( const HousingPartDef& part : pCatalog->getParts() )
        {
            (void)pCatalog->validatePart( part, listProblem );
            const bool bFits        = part._sizeX <= _settings._sizeX && part._sizeZ <= _settings._sizeZ;
            const bool bFitsRotated = part._sizeZ <= _settings._sizeX && part._sizeX <= _settings._sizeZ;
            if ( bFits == false && bFitsRotated == false )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "part '%#' (%#x%#) never fits this %#x%# plot", part._id.c_str(), part._sizeX, part._sizeZ, _settings._sizeX, _settings._sizeZ );
                listProblem.push_back( string( textBuilder.view() ) );
            }
        }
        for ( const string& problem : listProblem )
            context.addError( problem );
        // 부지 경계: 같은 씬의 다른 부지와 겹치거나 같은 id 를 쓰면 세이브가 남의 부지에 들어간다.
        const GameObject* pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        if ( pOwner->getPrimarySceneComponent() == nullptr )
        {
            context.addError( "the plot object needs a scene component - its position is the plot origin" );
            return;
        }
        const GameObjectManager* pManager = pOwner->getManager();
        if ( pManager == nullptr )
            return;
        const float32 cellSize = pCatalog->getRoot()._cellSize;
        const float3  origin   = getPlotOrigin();
        for ( const HousingPlotComponent* pOther : pManager->getComponentRegistry().getAll<HousingPlotComponent>() )
        {
            const GameObject* pOtherOwner = pOther->getOwner();
            if ( pOther == this || pOtherOwner == nullptr || pOtherOwner->getPrimarySceneComponent() == nullptr )
                continue; // 루트가 없는 부지는 제 검증이 알린다
            if ( pOther->_settings._plotID == _settings._plotID )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder2;
                textBuilder2.appendFormat( "plot id '%#' is also used by another plot in this scene", _settings._plotID.c_str() );
                context.addError( textBuilder2.view() );
            }
            const float3 otherOrigin = pOther->getPlotOrigin();
            const bool   bSeparateX  = origin._x + static_cast<float32>( _settings._sizeX ) * cellSize <= otherOrigin._x + Internal::kTouchEpsilon ||
                                    otherOrigin._x + static_cast<float32>( pOther->_settings._sizeX ) * cellSize <= origin._x + Internal::kTouchEpsilon;
            const bool bSeparateZ = origin._z + static_cast<float32>( _settings._sizeZ ) * cellSize <= otherOrigin._z + Internal::kTouchEpsilon ||
                                    otherOrigin._z + static_cast<float32>( pOther->_settings._sizeZ ) * cellSize <= origin._z + Internal::kTouchEpsilon;
            if ( bSeparateX == false && bSeparateZ == false )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "plot '%#' overlaps plot '%#'", _settings._plotID.c_str(), pOther->_settings._plotID.c_str() );
                context.addError( textBuilder.view() );
            }
        }
    }
} // namespace sw
