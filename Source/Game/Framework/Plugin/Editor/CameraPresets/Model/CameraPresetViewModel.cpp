#include "pch.h"

#include "Game/Framework/Plugin/Editor/CameraPresets/Model/CameraPresetViewModel.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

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

            // 원소 · 칸 이름은 런타임 로더(`CameraPresetCatalog::loadPreset`, `CameraViewDef` 의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kPresetElement   = "Preset";
            static constexpr const utf8* kViewElement     = "View";
            static constexpr const utf8* kOffsetAttribute = "offset";
        };
    } // namespace

    CameraPresetViewModel::CameraPresetViewModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, CameraPresetCatalog::kAssetType, std::move( readInteraction ) }
        , _catalog{}
        , _listPresetElement{}
        , _selectedIndex{}
        , _targetYawDegrees{ kDefaultTargetYawDegrees }
        , _bViewportDirty{ SW_FALSE }
    {
    }

    bool CameraPresetViewModel::loadRuntime( string_view text )
    {
        return _catalog.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void CameraPresetViewModel::rebuildRows()
    {
        using Internal = CameraPresetViewModelInternal;
        _listPresetElement.clear();
        if ( isRuntimeLoaded() )
            collectChildren( getDocument().getParsed().getRootIndex(), Internal::kPresetElement, _listPresetElement );
        // 로더는 `<Preset>` 을 문서 순서로 모두 넣는다(하나라도 틀리면 카탈로그 전체가 실패한다) — 번호로 짝짓는다. 수가 다르면 짝을 믿을 수 없어 행을 비운다.
        if ( isRuntimeLoaded() && matchRuntimeCount( _listPresetElement.size(), _catalog.getCount() ) == false )
            _listPresetElement.clear();
        // 고른 프리셋이 남아 있으면 그대로 두고(편집 · 되돌리기), 사라졌으면 첫 프리셋을 고른다.
        if ( _selectedIndex.isActiveInRange( _listPresetElement.size() ) == false )
            _selectedIndex.select( _listPresetElement.empty() ? ListSelection::kNone : 0 );
        _bViewportDirty = SW_TRUE; // 시점 칸이 바뀌었을 수 있다 — 카메라를 다시 놓는다
    }

    void CameraPresetViewModel::populateScene( Scene& scene )
    {
        GameObject*    pSubject = editor::EditorSceneUtil::spawnPreviewSubject( scene );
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
        if ( _selectedIndex.isActiveInRange( _listPresetElement.size() ) == false )
            return nullptr;
        return &_catalog.getAt( static_cast<size_t>( _selectedIndex.get() ) );
    }

    void CameraPresetViewModel::selectPreset( size_t presetIndex )
    {
        if ( presetIndex >= _listPresetElement.size() )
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

    bool CameraPresetViewModel::setViewNumber( string_view attribute, float32 value )
    {
        return setViewAttribute( makeNumber( attribute, value ) );
    }

    bool CameraPresetViewModel::setViewHeight( float32 height )
    {
        const CameraPresetDef* pPreset = findSelectedPreset();
        if ( pPreset == nullptr )
            return false;
        // 벡터 글은 이 형식의 데이터가 쓰는 대로 쉼표로 이은 x,y,z 다. 가로 자리는 그대로 둔다.
        const float3&                            offset = pPreset->_view._offset;
        StringBuilder<constant::buffer::kMax128> text;
        text.appendFormat( "%#,%#,%#", makeNumber( {}, offset._x )._value, makeNumber( {}, height )._value, makeNumber( {}, offset._z )._value );
        return setViewAttribute( CatalogXMLNewAttribute{ CameraPresetViewModelInternal::kOffsetAttribute, text.toString() } );
    }

    bool CameraPresetViewModel::setViewAttribute( const CatalogXMLNewAttribute& attribute )
    {
        using Internal = CameraPresetViewModelInternal;
        if ( _selectedIndex.isActiveInRange( _listPresetElement.size() ) == false )
            return false;
        const int32   presetElement = _listPresetElement[static_cast<size_t>( _selectedIndex.get() )];
        vector<int32> listView;
        collectChildren( presetElement, Internal::kViewElement, listView );
        // 시점 섹션을 적지 않은 프리셋(모든 칸이 기본값)은 그 칸 하나를 든 `<View>` 를 더한다
        if ( listView.empty() )
            return addElement( presetElement, Internal::kViewElement, { attribute } );
        return setAttributes( listView.front(), { attribute } );
    }

    const utf8* CameraPresetViewModel::getStatusText() const
    {
        const string& status = getSession().getStatus();
        if ( status.empty() == false )
            return status.c_str();
        if ( getDocument().getText().empty() )
            return "";
        return isRuntimeLoaded() ? SW_LOCKEY( "EdPlugin", "CameraPresetLoaded" ) : SW_LOCKEY( "EdPlugin", "CameraPresetUnreadable" );
    }
} // namespace sw::editor
