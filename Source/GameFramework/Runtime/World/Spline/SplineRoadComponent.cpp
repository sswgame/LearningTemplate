#include "pch.h"

#include "GameFramework/Runtime/World/Spline/SplineRoadComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationSlot.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Visual/Component/MeshComponent.h"

namespace sw
{
    namespace
    {
        struct SplineRoadComponentInternal
        {
            /** @brief 걸린 미리보기입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getPreviewSlot, ISplineRoadPreview, "SplineRoadPreview" )
        };
    } // namespace

    ISplineRoadPreview* ISplineRoadPreview::find()
    {
        return SplineRoadComponentInternal::getPreviewSlot().get();
    }

    bool ISplineRoadPreview::attach( ISplineRoadPreview* pPreview )
    {
        return SplineRoadComponentInternal::getPreviewSlot().setLogged( pPreview, "Spline road preview", "SplineRoadPreview" ) == RegistrationResult::Added;
    }

    void ISplineRoadPreview::detach( ISplineRoadPreview* pPreview )
    {
        (void)SplineRoadComponentInternal::getPreviewSlot().reset( pPreview );
    }

    const SplineRoadSection* SplineRoadShape::findSection( hashed_string id ) const
    {
        for ( const SplineRoadSection& section : _listSection )
        {
            if ( section._id == id )
                return &section;
        }
        return nullptr;
    }

    SplineRoadComponent::SplineRoadComponent()
        : _shape{}
        , _bFlattenTerrain{ false }
        , _terrainFalloff{ 4.0f }
        , _bakedMesh{}
        , _bakedSection{}
        , _previewState{}
        , _bReportedBakeMissing{ false }
    {
        setCanEverTick( ISplineRoadPreview::find() != nullptr );
    }

    SplineRoadComponent::~SplineRoadComponent() = default;

    void SplineRoadComponent::onPostLoad()
    {
        Component::onPostLoad();
        refreshPreview();
    }

    void SplineRoadComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        refreshPreview();
    }

    void SplineRoadComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const GameObject* const pOwner = getOwner();
        if ( _bakedMesh.empty() || pOwner == nullptr )
            return;
        // 같은 파일을 나눠 쓰고, 컴포넌트마다 이 길의 자기 구간(슬롯이 없으면 길 전체)을 자기 머티리얼로 그린다.
        const hashed_string& bakedSection = _bakedSection;
        const string&        bakedMesh    = _bakedMesh.path();
        pOwner->forEachComponentOfType<MeshComponent>( [&bakedSection, &bakedMesh]( MeshComponent* pMesh )
        {
            StringBuilder<constant::buffer::kMax128> section;
            if ( pMesh->getSectionName().empty() )
                section.append( bakedSection.view() );
            else
                section.appendFormat( "%#_%#", bakedSection.view(), pMesh->getSectionName().view() );
            pMesh->setMeshID( bakedMesh );
            pMesh->setSectionName( hashed_string( section.view() ) );
        } );
    }

    void SplineRoadComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        ISplineRoadPreview* const pPreview = ISplineRoadPreview::find();
        if ( _bakedMesh.empty() && pPreview != nullptr )
            pPreview->onTick( *this, context );
    }

    void SplineRoadComponent::onUnregister( GameObjectManager& manager )
    {
        ISplineRoadPreview* const pPreview = ISplineRoadPreview::find();
        if ( pPreview != nullptr )
            pPreview->release( *this, manager );
        Component::onUnregister( manager );
    }

    void SplineRoadComponent::setShape( const SplineRoadShape& shape )
    {
        _shape = shape;
        refreshPreview();
    }

    void SplineRoadComponent::refreshPreview()
    {
        if ( _bakedMesh.empty() == false )
            return; // 시작할 때 건다(`onBeginPlay`)
        ISplineRoadPreview* const pPreview = ISplineRoadPreview::find();
        if ( pPreview != nullptr )
        {
            pPreview->rebuild( *this );
            return;
        }
        if ( _bReportedBakeMissing )
            return;
        _bReportedBakeMissing = true;
        SW_LOG_ERROR_ID( "SplineRoadComponent.NotBaked", "The road on '%#' has no baked mesh and this configuration cannot build one - cook the scene", getOwner() != nullptr ? getOwner()->getName().c_str() : "" );
    }
} // namespace sw
