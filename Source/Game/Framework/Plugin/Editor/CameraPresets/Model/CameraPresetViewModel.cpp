#include "pch.h"

#include "Game/Framework/Plugin/Editor/CameraPresets/Model/CameraPresetViewModel.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Runtime/Character/Camera/CameraModeState.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct CameraPresetViewModelInternal
        {
            /// @brief 대상 캡슐의 높이(m)입니다 — 사람 크기로 서서 카메라가 무엇을 보는지 가늠하게 한다.
            static constexpr float32 kSubjectHeight = 1.8f;
            /// @brief 프리셋이 따르는 초점의 지면 위 높이(m)입니다(대상의 가운데 높이).
            static constexpr float32 kFocusHeight = 1.0f;
            /// @brief 미리보기 바닥의 높이입니다(`EditorPreviewEnvironment::_floorHeight` 기본값).
            static constexpr float32 kFloorHeight = -0.5f;
        };
    } // namespace

    CameraPresetViewModel::CameraPresetViewModel()
        : _pCatalog{ make_shared<CameraPresetCatalog>() }
        , _selectedIndex{}
        , _targetYawDegrees{ kDefaultTargetYawDegrees }
        , _bViewportDirty{ SW_FALSE }
    {
    }

    ToolAssetLoadResult CameraPresetViewModel::readDocument( string_view path, SharedAssetRef<CameraPresetCatalog>& outStaged, string& outStatus ) const
    {
        outStaged = SharedAssetCache<CameraPresetCatalog>::acquire( path );
        if ( outStaged == nullptr )
        {
            outStatus = SW_LOCKEY( "EdPlugin", "CameraPresetUnreadable" );
            return ToolAssetLoadResult::Malformed;
        }
        return ToolAssetLoadResult::Loaded;
    }

    void CameraPresetViewModel::applyDocument( string_view /*path*/, SharedAssetRef<CameraPresetCatalog>&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _pCatalog = std::move( staged );
        _selectedIndex.select( _pCatalog->isEmpty() ? ListSelection::kNone : 0 );
        _bViewportDirty = SW_TRUE;
        _status         = SW_LOCKEY( "EdPlugin", "CameraPresetLoaded" );
    }

    void CameraPresetViewModel::populateScene( Scene& scene )
    {
        GameObject*    pSubject = editor::spawnPreviewSubject( scene );
        MeshComponent* pMesh    = pSubject != nullptr ? pSubject->addComponent<MeshComponent>() : nullptr;
        if ( pMesh != nullptr )
        {
            pMesh->setMeshID( MeshAssetFormat::kBuiltinCapsule );
            pMesh->setLocalPosition( float3{ 0.0f, CameraPresetViewModelInternal::kFloorHeight + CameraPresetViewModelInternal::kSubjectHeight * 0.5f, 0.0f } ); // 바닥에 선다
            pMesh->setLocalScale( float3{ 0.5f, CameraPresetViewModelInternal::kSubjectHeight * 0.5f, 0.5f } );
        }
        _bViewportDirty = SW_TRUE; // 새 씬의 카메라를 프리셋 자리에 다시 놓는다
    }

    const CameraPresetDef* CameraPresetViewModel::findSelectedPreset() const
    {
        if ( _selectedIndex.isActiveInRange( _pCatalog->getCount() ) == false )
            return nullptr;
        return &_pCatalog->getAt( static_cast<size_t>( _selectedIndex.get() ) );
    }

    void CameraPresetViewModel::selectPreset( size_t presetIndex )
    {
        if ( presetIndex >= _pCatalog->getCount() )
            return;
        _selectedIndex.select( static_cast<int32>( presetIndex ) );
        _bViewportDirty = SW_TRUE;
    }

    bool CameraPresetViewModel::takeViewportPose( const float2& imageSize, CameraPresetViewportPose& outPose )
    {
        const CameraPresetDef* pPreset = findSelectedPreset();
        if ( _bViewportDirty == false || pPreset == nullptr )
            return false;
        _bViewportDirty = SW_FALSE;

        CameraTarget target{};
        target._focus = float3{ 0.0f, CameraPresetViewModelInternal::kFloorHeight + CameraPresetViewModelInternal::kFocusHeight, 0.0f };
        target._yaw   = _targetYawDegrees * MathUtil::kDegreeToRadian;
        if ( imageSize._y > 1.0f )
            target._aspectRatio = imageSize._x / imageSize._y;

        const CameraPose pose = CameraModeState::evaluatePreset( *pPreset, target );
        // 포즈의 시선(+Z 를 회전으로 돌린 방향)을 뷰포트 요 · 피치 규약(시선 = (-sin 요 cos 피치, -sin 피치, -cos 요 cos 피치))으로 바꾼다.
        const float3 forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pose._rotation.toMatrix() ).normalized();
        outPose._position     = pose._position;
        outPose._pitch        = MathUtil::asin( MathUtil::clamp( -forward._y, -1.0f, 1.0f ) );
        outPose._yaw          = OrientationUtil::computeYaw( forward * -1.0f );
        outPose._fieldOfViewY = pose._fieldOfViewY;
        return true;
    }

} // namespace sw::editor
