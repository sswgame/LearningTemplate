#include "pch.h"

#include "Editor/Panels/Asset/Mesh/Model/MeshPreviewViewModel.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/StrandHairComponent.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/Rendering/Visual/StrandGroomAsset.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct MeshPreviewViewModelInternal
        {
            static constexpr float32 kMinFrameRadius = 0.01f;

            /// @brief 경계 구 반지름에 곱해 화면 가장자리에 붙지 않게 하는 여유 비율입니다.
            static constexpr float32 kFrameMargin = 1.15f;
            /// @brief 미리보기 가닥 굵기의 하한(m)입니다 — `StrandHairComponent` 굵기 칸의 `Min` 과 같다(칸이 비공개라 값을 읽어 오지 못한다).
            static constexpr float32 kMinGroomWidth = 0.0001f;

            /** @brief 경계 반지름 @p radius 로 카메라를 맞출 반지름입니다(여유를 곱한다. 점 하나 같은 대상도 보이게 하한을 둔다). */
            static float32 makeFrameRadius( float32 radius )
            {
                return MathUtil::max( radius, kMinFrameRadius ) * kFrameMargin;
            }

            // 가닥 컴포넌트의 그룸 · 굵기 칸은 setter 없는 PROPERTY 다 — 인스펙터처럼 리플렉션 칸으로 읽고 쓴다(`TypeInfo::requireCodeProperty`, 이름이 바뀌면 치명 오류).
            static AssetRef<StrandGroomAsset>& editGroomRef( StrandHairComponent& hair )
            {
                return *StrandHairComponent::StaticType()->requireCodeProperty( hashed_string( "_groom" ) ).getValuePointer<AssetRef<StrandGroomAsset>>( &hair );
            }

            static const PropertyInfo& getWidthProperty()
            {
                return StrandHairComponent::StaticType()->requireCodeProperty( hashed_string( "_width" ) );
            }
        };
    } // namespace

    MeshPreviewViewModel::MeshPreviewViewModel()
        : _subject{}
        , _previewMeshPath{}
        , _groom{}
        , _lodChoice{ kAutoLOD }
        , _bGroomDocument{ SW_FALSE }
        , _bFramed{ SW_FALSE }
    {
    }

    bool MeshPreviewViewModel::isGroomPath( string_view assetPath )
    {
        return AssetRefBase::isPathOfTarget( assetPath, StrandGroomAsset::kAssetType );
    }

    ToolAssetLoadResult MeshPreviewViewModel::readDocument( string_view /*path*/, string& /*outStaged*/, string& outStatus ) const
    {
        // 메시는 미리보기 메시 컴포넌트가 읽는다(비동기) — 읽기 실패는 컴포넌트가 로그로 남기고 상태 줄 · 표가 알린다(`syncSubject`).
        outStatus = SW_LOCKEY( "EdStatus", "Loaded" );
        return ToolAssetLoadResult::Loaded;
    }

    void MeshPreviewViewModel::applyDocument( string_view /*path*/, string&& /*staged*/, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _previewMeshPath.clear(); // 다음 `syncSubject` 가 새 문서의 메시를 걸고 카메라를 다시 맞춘다
        _bFramed   = SW_FALSE;
        _lodChoice = kAutoLOD; // 고른 단계는 앞 메시의 것이다 — 새 메시에 그 단계가 없을 수 있다
    }

    void MeshPreviewViewModel::populateScene( Scene& scene )
    {
        GameObject* pSubject = editor::EditorSceneUtil::spawnPreviewSubject( scene );
        if ( pSubject != nullptr )
            (void)pSubject->addComponent<MeshComponent>(); // 메시 경로는 문서를 읽은 뒤 건다(syncSubject)
        _subject = pSubject != nullptr ? pSubject->getHandle() : GameObjectHandle{};
        _previewMeshPath.clear(); // 새 씬의 메시에는 아직 경로가 없다
        _groom.reset();           // 새 씬의 대상에는 가닥 컴포넌트도 없다
        _bGroomDocument = SW_FALSE;
        _bFramed        = SW_FALSE;
    }

    MeshComponent* MeshPreviewViewModel::findSubject( Scene* pScene ) const
    {
        GameObject* pSubject = EditorSceneUtil::findObjectInScene( pScene, _subject );
        return pSubject != nullptr ? pSubject->getComponent<MeshComponent>() : nullptr;
    }

    StrandHairComponent* MeshPreviewViewModel::findGroomSubject( Scene* pScene ) const
    {
        GameObject* pSubject = _bGroomDocument == SW_TRUE ? EditorSceneUtil::findObjectInScene( pScene, _subject ) : nullptr;
        return pSubject != nullptr ? pSubject->getComponent<StrandHairComponent>() : nullptr;
    }

    void MeshPreviewViewModel::showDocument( MeshComponent& mesh, string_view assetPath )
    {
        GameObject&          subject = mesh.getOwner();
        StrandHairComponent* pHair   = subject.getComponent<StrandHairComponent>();
        _bGroomDocument              = isGroomPath( assetPath ) ? SW_TRUE : SW_FALSE;
        _groom.reset();
        if ( _bGroomDocument == SW_TRUE )
        {
            // 가닥은 컴포넌트가 그릴 때 그룸을 받는다(`StrandHairComponent::writeDrawData`). 가닥 수 · 경계는 같은 공유 캐시의 받은 때 판으로 읽는다(Reload 가 다시 받는다).
            if ( pHair == nullptr )
                pHair = subject.addComponent<StrandHairComponent>();
            if ( pHair != nullptr )
                MeshPreviewViewModelInternal::editGroomRef( *pHair ) = assetPath;
            _groom = SharedAssetCache<StrandGroomAsset>::acquire( assetPath ).snapshot();
        }
        else
        {
            // 절차 가닥(그룸 없는 가닥 컴포넌트의 기본 모양)이 메시 위에 남지 않게 뗀다.
            if ( pHair != nullptr )
                (void)subject.removeComponent( pHair );
            mesh.setMeshID( assetPath );
        }
        mesh.setVisible( _bGroomDocument == SW_FALSE );
    }

    bool MeshPreviewViewModel::tryGetGroomFrameSphere( float3& outCenter, float32& outRadius )
    {
        if ( _groom == nullptr || _groom->_listPoint.empty() )
        {
            _status = SW_LOCTEXT( "EditorMeshPreview", "GroomReadFailed", "The groom could not be read - see the log" );
            return false;
        }
        float3 boundsMin = _groom->_listPoint[0];
        float3 boundsMax = _groom->_listPoint[0];
        for ( const float3& point : _groom->_listPoint )
        {
            boundsMin = float3{ MathUtil::min( boundsMin._x, point._x ), MathUtil::min( boundsMin._y, point._y ), MathUtil::min( boundsMin._z, point._z ) };
            boundsMax = float3{ MathUtil::max( boundsMax._x, point._x ), MathUtil::max( boundsMax._y, point._y ), MathUtil::max( boundsMax._z, point._z ) };
        }
        outCenter = float3{ ( boundsMin._x + boundsMax._x ) * 0.5f, ( boundsMin._y + boundsMax._y ) * 0.5f, ( boundsMin._z + boundsMax._z ) * 0.5f };
        outRadius = MeshPreviewViewModelInternal::makeFrameRadius( ( boundsMax - boundsMin ).getLength() * 0.5f );
        _status   = SW_LOCKEY( "EdStatus", "Loaded" );
        return true;
    }

    bool MeshPreviewViewModel::syncSubject( Scene* pScene, string_view assetPath, float3& outCenter, float32& outRadius )
    {
        MeshComponent* pMesh = findSubject( pScene );
        if ( pMesh == nullptr )
            return false;
        if ( string_view{ _previewMeshPath } != assetPath )
        {
            showDocument( *pMesh, assetPath );
            _previewMeshPath = assetPath;
            _bFramed         = SW_FALSE;
            SW_LOG_INFO_ID( "MeshPreviewPanel.MeshPreviewShowing", "Mesh Preview showing '%#'", _previewMeshPath );
        }
        if ( _bFramed )
            return false;
        if ( _bGroomDocument == SW_TRUE )
        {
            // 그룸은 받은 자리에서 읽힌다(공유 캐시) — 읽지 못했으면 상태 줄에 남기고 다시 맞추려 하지 않는다(Reload 가 다시 건다).
            _bFramed = SW_TRUE;
            return tryGetGroomFrameSphere( outCenter, outRadius );
        }
        const Mesh* pLoaded = pMesh->getRawMesh();
        if ( pLoaded == nullptr )
        {
            if ( pMesh->isMeshLoading() == false )
                _status = SW_LOCKEY( "EdStatus", "MeshReadFailed" );
            return false; // 읽는 중 — 읽힌 뒤 한 번 카메라를 맞춘다
        }
        const float3& boundsMin = pLoaded->getLocalBoundsMin();
        const float3& boundsMax = pLoaded->getLocalBoundsMax();
        outCenter               = float3{ ( boundsMin._x + boundsMax._x ) * 0.5f, ( boundsMin._y + boundsMax._y ) * 0.5f, ( boundsMin._z + boundsMax._z ) * 0.5f };
        outRadius               = MeshPreviewViewModelInternal::makeFrameRadius( pLoaded->getBoundingRadius() );
        _bFramed                = SW_TRUE;
        _status                 = SW_LOCKEY( "EdStatus", "Loaded" );
        return true;
    }

    void MeshPreviewViewModel::applyLODChoice( Scene* pScene ) const
    {
        GameObjectManager* pManager = Scene::findObjectManager( pScene );
        if ( pManager == nullptr )
            return;
        pManager->getSubsystem<MeshLODSubsystem>().setForcedLOD( _lodChoice );
    }

    void MeshPreviewViewModel::gatherLOD( Scene* pScene, MeshPreviewLODState& outState ) const
    {
        outState._listLOD.clear();
        outState._lodCount                  = 0;
        outState._drawnLOD                  = 0;
        outState._vertexCount               = 0;
        outState._triangleCount             = 0;
        outState._bMeshRead                 = SW_FALSE;
        const MeshComponent* const pSubject = findSubject( pScene );
        outState._bHasSubject               = pSubject != nullptr ? SW_TRUE : SW_FALSE;
        outState._bLoading                  = pSubject != nullptr && pSubject->isMeshLoading() ? SW_TRUE : SW_FALSE;
        const Mesh* const pMesh             = pSubject != nullptr ? pSubject->getRawMesh() : nullptr;
        if ( pMesh == nullptr )
            return;
        outState._bMeshRead     = SW_TRUE;
        outState._lodCount      = pMesh->getLODCount();
        outState._drawnLOD      = pSubject->getLODIndex();
        outState._vertexCount   = pMesh->getVertexCount();
        outState._triangleCount = static_cast<uint32>( pMesh->getIndexCount() / 3u );
        for ( const MeshLOD& level : pMesh->getLODs() )
        {
            MeshPreviewLODRow& row = outState._listLOD.emplace_back();
            row._vertexCount       = static_cast<uint32>( level._vertexCount );
            row._triangleCount     = static_cast<uint32>( level._indexCount / 3u );
            row._error             = level._error;
        }
    }

    void MeshPreviewViewModel::gatherGroom( Scene* pScene, MeshPreviewGroomState& outState ) const
    {
        outState                               = MeshPreviewGroomState{};
        outState._bGroom                       = _bGroomDocument;
        const StrandHairComponent* const pHair = findGroomSubject( pScene );
        if ( pHair == nullptr || _groom == nullptr )
            return;
        outState._bRead       = SW_TRUE;
        outState._strandCount = _groom->getStrandCount();
        outState._pointCount  = _groom->_pointCount;
        outState._width       = MeshPreviewViewModelInternal::getWidthProperty().getValue<float32>( pHair );
    }

    void MeshPreviewViewModel::setGroomWidth( Scene* pScene, float32 width ) const
    {
        StrandHairComponent* const pHair = findGroomSubject( pScene );
        if ( pHair != nullptr )
            MeshPreviewViewModelInternal::getWidthProperty().setValue<float32>( pHair, MathUtil::max( width, MeshPreviewViewModelInternal::kMinGroomWidth ) );
    }
} // namespace sw::editor
