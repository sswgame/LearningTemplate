#include "pch.h"

#include "Editor/Panels/Asset/Physics/Model/DestructionPreviewViewModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Asset/AssetImportPathFilter.h"
#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorImportEditModel.h"

#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Destruction/DestructionProfile.h"
#include "Engine/World/Destruction/DestructionState.h"
#include "Engine/World/Destruction/Fracture/FractureAsset.h"
#include "Engine/World/Destruction/Fracture/FractureComponent.h"
#include "Engine/World/Destruction/Fracture/FractureSettings.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/PhysicsBodyType.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct DestructionPreviewViewModelInternal
        {
            /// @brief 떼어 낸 원문을 읽을 때 로그에 찍는 이름입니다(편집 중인 글이라 파일 경로가 아니다).
            static constexpr const utf8* kEditLabel = "destruction profile (edited)";
            /// @brief 없는 파일을 열 때의 새 문서입니다 — 모든 칸이 형식 기본값이다.
            static constexpr const utf8* kNewDocumentText = "<DestructionProfile />\n";
            /// @brief 바닥 바디의 반 크기(미터)입니다. 위 면이 y = 0 이다(보이는 바닥과 같은 높이).
            static constexpr float3 kFloorHalfExtents{ 4.0f, 0.5f, 4.0f };

            /** @brief 절 하나의 편집 인스턴스 · 형식 · 원소 이름입니다(루트 절은 원소 이름이 없다 — 루트 원소 자신의 속성이다). */
            struct SectionRef
            {
                void*           _pInstance{ nullptr };
                const TypeInfo* _pType{ nullptr };
                const utf8*     _pElement{ nullptr };
            };

            static SectionRef findSection( DestructionProfile& profile, DestructionProfileSection section )
            {
                switch ( section )
                {
                    case DestructionProfileSection::Root:
                        return SectionRef{ &profile._root, DestructionRootParams::StaticType(), nullptr };
                    case DestructionProfileSection::Links:
                        return SectionRef{ &profile._link, DestructionLinkParams::StaticType(), DestructionProfile::kLinksElement };
                    case DestructionProfileSection::Impact:
                        return SectionRef{ &profile._impact, DestructionImpactParams::StaticType(), DestructionProfile::kImpactElement };
                    case DestructionProfileSection::Debris:
                        return SectionRef{ &profile._debris, DestructionDebrisParams::StaticType(), DestructionProfile::kDebrisElement };
                    case DestructionProfileSection::Network:
                        return SectionRef{ &profile._network, DestructionNetworkParams::StaticType(), DestructionProfile::kNetworkElement };
                }
                return SectionRef{};
            }

            /** @brief @p root 의 자식 원소 @p pName 입니다. 없으면 끝에 더합니다(적지 않은 절을 처음 고칠 때). */
            static XMLNode findOrAppendChild( const XMLNode& root, const utf8* pName )
            {
                const XMLNode child = root.findChild( pName );
                return child.isValid() ? child : root.appendChild( pName );
            }

            /** @brief 원문 @p text 를 주석을 남긴 채 읽어 루트 원소를 돌려줍니다. 글이 XML 이 아니거나 루트가 프로필이 아니면 무효 노드입니다. */
            static XMLNode parseProfileRoot( XMLDocument& outDocument, string_view text )
            {
                return outDocument.parseKeepingComments( text, kEditLabel ) ? outDocument.getRoot( DestructionProfile::kRootElement ) : XMLNode{};
            }

            /// @brief 조각 상자의 꼭짓점 수와, 꼭짓점 번호에서 축마다의 끝(최소 · 최대)을 고르는 비트입니다.
            static constexpr uint32 kBoxCornerCount = 8;
            static constexpr uint32 kArrAxisBit[]   = { 1u, 2u, 4u };

            /**
             * @brief 조각 @p piece 의 메시 공간 점 @p point 가 지금 놓인 자리입니다 — 본 로컬 변환의 뜻 그대로다(`FractureRenderUnits::makeBoneTransform`: 회전( p − 무게 중심 ) × 배율 + 이동).
             *        @p pPose 가 없으면(상태를 시작하기 전) 쪼개기 전 자리 그대로다.
             */
            static float3 placePoint( const FractureAsset& asset, const BoneTransform* pPose, uint32 piece, const float3& point )
            {
                if ( pPose == nullptr )
                    return point;
                return float3::transform( point - asset._graph._listNode[piece]._centroid, pPose->_rotation ) * pPose->_scale._x + pPose->_translation;
            }

            /** @brief 임계값 목록을 파일의 꼴(빈칸으로 나눈 수)로 적습니다. */
            static string makeThresholdText( const vector<float32>& listThreshold )
            {
                StringBuilder<constant::buffer::kMax256> text;
                for ( size_t depth = 0; depth < listThreshold.size(); ++depth )
                {
                    if ( depth > 0 )
                        text.append( " " );
                    text.append( listThreshold[depth] );
                }
                return text.toString();
            }
        };
    } // namespace

    DestructionPreviewViewModel::DestructionPreviewViewModel()
        : _pProfile{ make_unique<DestructionProfile>() }
        , _text{}
        , _subjectMeshInput{}
        , _subjectMeshPath{}
        , _spawnedProfilePath{}
        , _subject{}
        , _impactStrain{ kDefaultImpactStrain }
        , _impactRadius{ kDefaultImpactRadius }
        , _impactImpulse{ kDefaultImpactImpulse }
        , _fracturePieceCount{ static_cast<int32>( FractureSettings{}._pieceCount ) }
        , _fractureSeed{ static_cast<int32>( FractureSettings{}._seed ) }
        , _bDrawPieces{ SW_FALSE }
        , _bDrawLinks{ SW_FALSE }
        , _bAnchorBottom{ SW_FALSE }
        , _bRespawnPending{ SW_FALSE }
    {
    }

    DestructionPreviewViewModel::~DestructionPreviewViewModel() = default;

    bool DestructionPreviewViewModel::isProfilePath( string_view assetPath )
    {
        return AssetRefBase::isPathOfTarget( assetPath, DestructionProfile::kAssetType );
    }

    ToolAssetLoadResult DestructionPreviewViewModel::readDocument( string_view path, string& outStaged, string& outStatus ) const
    {
        const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( path );
        if ( diskPath.has_value() == false || FileUtil::isRegularFile( *diskPath ) == false )
        {
            // 새 문서 — 기본값 프로필로 시작하고 저장하면 파일을 만든다.
            outStaged = DestructionPreviewViewModelInternal::kNewDocumentText;
            outStatus = SW_LOCTEXT( "EditorDestruction", "NewProfile", "New destruction profile - saving creates the file" );
            return ToolAssetLoadResult::Missing;
        }
        string text;
        if ( FileUtil::readTextFile( *diskPath, text ).has_value() == false )
        {
            outStatus = SW_LOCTEXT( "EditorDestruction", "ProfileReadFailed", "The destruction profile could not be read" );
            return ToolAssetLoadResult::Malformed;
        }
        DestructionProfile check;
        if ( check.loadFromDetachedText( text, path ) == false )
        {
            outStatus = SW_LOCTEXT( "EditorDestruction", "ProfileUnreadable", "The destruction profile does not read - see the log" );
            return ToolAssetLoadResult::Malformed;
        }
        outStaged = std::move( text );
        outStatus = SW_LOCKEY( "EdStatus", "Loaded" );
        return ToolAssetLoadResult::Loaded;
    }

    void DestructionPreviewViewModel::applyDocument( string_view path, string&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _text = std::move( staged );
        // 읽기 단계가 같은 글을 이미 읽어 보았다 — 여기서는 편집 사본을 채울 뿐이다(새 문서의 글도 프로필로 읽힌다).
        (void)_pProfile->loadFromDetachedText( _text, path );
        requestRespawn(); // 다른 프로필이다 — 대상을 온전한 채로 다시 놓는다
    }

    bool DestructionPreviewViewModel::saveDocument( AssetWriter& writer, const DiskPath& diskPath )
    {
        const AssetWriteResult written = writer.writeText( diskPath, _text );
        if ( written == AssetWriteResult::Refused )
        {
            _status = SW_LOCKEY( "EdStatus", "NotSavedReadOnly" );
            return false;
        }
        if ( written == AssetWriteResult::Failed )
        {
            _status = SW_LOCKEY( "EdStatus", "NotSavedWriteFailed" );
            return false;
        }
        requestRespawn(); // 저장 뒤 공유 캐시가 다시 읽은 프로필로 대상을 다시 놓는다
        _status = SW_LOCKEY( "EdStatus", "Saved" );
        return true;
    }

    bool DestructionPreviewViewModel::applyText( string_view text )
    {
        DestructionProfile check;
        if ( check.loadFromDetachedText( text, DestructionPreviewViewModelInternal::kEditLabel ) == false )
        {
            SW_LOG_ERROR_ID( "DestructionPreview.UndoSnapshotUnreadable", "파괴 프로필의 되돌리기 글을 읽지 못해 프로필을 그대로 둔다" );
            return false;
        }
        *_pProfile = std::move( check );
        _text      = text;
        return true;
    }

    void* DestructionPreviewViewModel::editSection( DestructionProfileSection section )
    {
        return DestructionPreviewViewModelInternal::findSection( *_pProfile, section )._pInstance;
    }

    const TypeInfo* DestructionPreviewViewModel::getSectionType( DestructionProfileSection section ) const
    {
        return DestructionPreviewViewModelInternal::findSection( *_pProfile, section )._pType;
    }

    void DestructionPreviewViewModel::acceptEditedText( string text, const utf8* pLabel )
    {
        using Internal = DestructionPreviewViewModelInternal;
        DestructionProfile check;
        if ( check.loadFromDetachedText( text, Internal::kEditLabel ) == false )
        {
            // 격자가 편집 사본을 먼저 고쳤다 — 원문으로 되돌려 화면의 값과 문서가 갈리지 않게 한다.
            (void)_pProfile->loadFromDetachedText( _text, Internal::kEditLabel );
            _status = SW_LOCTEXT( "EditorDestruction", "EditRefused", "The value does not fit the destruction profile rules - see the log" );
            return;
        }
        if ( text == _text )
            return; // 같은 글이면 바뀐 것이 없다 — 되돌리기 단계를 남기지 않는다
        *_pProfile = std::move( check );
        _text      = std::move( text );
        if ( _pEditRecorder != nullptr ) // 창구는 패널이 건다 — 걸지 않은 단위 테스트는 알리지 않는다
            _pEditRecorder->notifyEdited( pLabel );
    }

    void DestructionPreviewViewModel::commitSection( DestructionProfileSection section, const utf8* pLabel )
    {
        using Internal = DestructionPreviewViewModelInternal;
        XMLDocument   document;
        const XMLNode root = Internal::parseProfileRoot( document, _text );
        if ( root.isValid() == false )
        {
            _status = SW_LOCKEY( "EdStatus", "FileNotWellFormedXML" );
            return;
        }
        const Internal::SectionRef sectionRef = Internal::findSection( *_pProfile, section );
        const XMLNode              element    = sectionRef._pElement != nullptr ? Internal::findOrAppendChild( root, sectionRef._pElement ) : root;
        XMLFields::writeProperties( element, sectionRef._pInstance, nullptr, *sectionRef._pType ); // 기본값 없이 — 고친 절의 칸을 모두 적는다(기본값으로 되돌린 칸의 옛 글이 남지 않게)
        acceptEditedText( document.saveToString(), pLabel );
    }

    void DestructionPreviewViewModel::commitStrainThresholdList( const utf8* pLabel )
    {
        using Internal = DestructionPreviewViewModelInternal;
        XMLDocument   document;
        const XMLNode root = Internal::parseProfileRoot( document, _text );
        if ( root.isValid() == false )
        {
            _status = SW_LOCKEY( "EdStatus", "FileNotWellFormedXML" );
            return;
        }
        const DestructionStrainParams strainShape{};
        const XMLNode                 strain = Internal::findOrAppendChild( root, DestructionProfile::kStrainElement );
        strain.setAttribute( XMLFields::getFieldAttributeName( strainShape, strainShape._listThreshold ).c_str(), string_view{ Internal::makeThresholdText( _pProfile->_listStrainThreshold ) } );
        acceptEditedText( document.saveToString(), pLabel );
    }

    void DestructionPreviewViewModel::commitRootProperty( const PropertyInfo& /*property*/ )
    {
        commitSection( DestructionProfileSection::Root, "Edit Destruction Profile" );
    }

    void DestructionPreviewViewModel::commitLinksProperty( const PropertyInfo& /*property*/ )
    {
        commitSection( DestructionProfileSection::Links, "Edit Destruction Links" );
    }

    void DestructionPreviewViewModel::commitImpactProperty( const PropertyInfo& /*property*/ )
    {
        commitSection( DestructionProfileSection::Impact, "Edit Destruction Impact" );
    }

    void DestructionPreviewViewModel::commitDebrisProperty( const PropertyInfo& /*property*/ )
    {
        commitSection( DestructionProfileSection::Debris, "Edit Destruction Debris" );
    }

    void DestructionPreviewViewModel::commitNetworkProperty( const PropertyInfo& /*property*/ )
    {
        commitSection( DestructionProfileSection::Network, "Edit Destruction Network" );
    }

    const vector<float32>& DestructionPreviewViewModel::getStrainThresholdList() const
    {
        return _pProfile->_listStrainThreshold;
    }

    void DestructionPreviewViewModel::setStrainThreshold( uint32 depth, float32 value )
    {
        vector<float32>& listThreshold = _pProfile->_listStrainThreshold;
        const bool       bNoEdit       = depth >= listThreshold.size() || value <= 0.0f; // 0 이하 임계값은 읽기가 받지 않는다
        if ( bNoEdit || listThreshold[depth] == value )
            return;
        listThreshold[depth] = value;
        commitStrainThresholdList( "Edit Strain Threshold" );
    }

    void DestructionPreviewViewModel::addStrainThreshold()
    {
        vector<float32>& listThreshold = _pProfile->_listStrainThreshold;
        if ( listThreshold.empty() )
            return;                                      // 읽힌 프로필의 표는 비지 않는다
        listThreshold.push_back( listThreshold.back() ); // 더 깊은 묶음이 쓰던 값(마지막 값) 그대로라 더해도 동작이 같다
        commitStrainThresholdList( "Add Strain Threshold" );
    }

    void DestructionPreviewViewModel::removeStrainThreshold()
    {
        vector<float32>& listThreshold = _pProfile->_listStrainThreshold;
        if ( listThreshold.size() < 2 )
            return;
        listThreshold.pop_back();
        commitStrainThresholdList( "Remove Strain Threshold" );
    }

    void DestructionPreviewViewModel::populateScene( Scene& scene )
    {
        GameObjectManager*  pManager = scene.getObjectManager();
        GameObject*         pFloor   = pManager != nullptr ? pManager->createGameObject( hashed_string( "PreviewFloorBody" ) ) : nullptr;
        RigidBodyComponent* pBody    = pFloor != nullptr ? pFloor->addComponent<RigidBodyComponent>() : nullptr;
        if ( pBody != nullptr )
        {
            // 보이는 바닥(환경)과 같은 높이의 정적 바디다 — 떨어진 조각이 그 위에 쌓인다. 층 · 재질은 컴포넌트 기본값을 쓴다.
            PhysicsShapeDesc3D floorBox;
            floorBox._halfExtents   = DestructionPreviewViewModelInternal::kFloorHalfExtents;
            floorBox._localPosition = float3{ 0.0f, -DestructionPreviewViewModelInternal::kFloorHalfExtents._y, 0.0f };
            pBody->setShape( floorBox );
            pBody->setBodyType( PhysicsBodyType::Static );
        }
        _subject = GameObjectHandle{}; // 새 씬에는 대상이 없다
        requestRespawn();
    }

    void DestructionPreviewViewModel::commitSubjectMeshPath()
    {
        _subjectMeshPath = _subjectMeshInput;
        requestRespawn();
    }

    void DestructionPreviewViewModel::setBottomAnchored( bool bAnchorBottom )
    {
        if ( isBottomAnchored() == bAnchorBottom )
            return;
        _bAnchorBottom = bAnchorBottom ? SW_TRUE : SW_FALSE;
        requestRespawn(); // 앵커는 구조 상태를 시작할 때 정해진다 — 다시 놓아야 듣는다
    }

    FractureComponent* DestructionPreviewViewModel::findSubject( Scene* pScene ) const
    {
        GameObject* pSubject = EditorSceneUtil::findObjectInScene( pScene, _subject );
        return pSubject != nullptr ? pSubject->getComponent<FractureComponent>() : nullptr;
    }

    void DestructionPreviewViewModel::syncSubject( Scene* pScene, string_view profilePath )
    {
        if ( pScene == nullptr || _subjectMeshPath.empty() )
            return;
        GameObjectManager* const pManager = pScene->getObjectManager();
        const bool               bCurrent = _bRespawnPending == SW_FALSE && string_view{ _spawnedProfilePath } == profilePath;
        if ( pManager == nullptr || bCurrent )
            return;
        // 실패해도 같은 경로로 프레임마다 다시 놓지 않는다(경로를 고치고 Spawn 을 다시 누른다).
        _bRespawnPending    = SW_FALSE;
        _spawnedProfilePath = profilePath;
        pManager->destroyGameObject( _subject ); // 빈 핸들 · 이미 지운 대상이면 아무것도 하지 않는다
        _subject = GameObjectHandle{};

        // 온전할 때 그릴 메시와 파괴 컴포넌트다(`FractureComponent` 머리말) — 파쇄 에셋은 메시 곁의 `.fracture` 를 찾는다. 온전한 동안의 충돌 바디는 두지 않는다(바닥에 놓인 채 서 있다).
        GameObject* const        pSubject  = pManager->createGameObject( hashed_string( "PreviewDestructible" ) );
        MeshComponent* const     pMesh     = pSubject != nullptr ? pSubject->addComponent<MeshComponent>() : nullptr;
        FractureComponent* const pFracture = pMesh != nullptr ? pSubject->addComponent<FractureComponent>() : nullptr;
        if ( pFracture == nullptr )
        {
            _status = SW_LOCTEXT( "EditorDestruction", "SubjectNotPlaced", "The destructible could not be placed in the preview scene" );
            return;
        }
        pMesh->setMeshID( _subjectMeshPath );
        pFracture->setProfilePath( profilePath ); // 미리보는 것은 열린 프로필이다
        pFracture->setAnchorMode( isBottomAnchored() ? FractureAnchorMode::Bottom : FractureAnchorMode::None );
        _subject = pSubject->getHandle();
        _status  = SW_LOCTEXT( "EditorDestruction", "SubjectPlaced", "Destructible placed - Impact breaks it" );
        SW_LOG_INFO_ID( "DestructionPreviewPanel.SubjectPlaced", "파괴 미리보기가 '%#' 를 프로필 '%#' 로 놓았다", _subjectMeshPath, profilePath );
    }

    void DestructionPreviewViewModel::gatherPreview( Scene* pScene, DestructionPreviewState& outState ) const
    {
        outState                                 = DestructionPreviewState{};
        const FractureComponent* const pFracture = findSubject( pScene );
        if ( pFracture == nullptr )
            return;
        outState._bHasSubject      = SW_TRUE;
        outState._bHasFractureData = pFracture->hasFractureData() ? SW_TRUE : SW_FALSE;
        outState._bFractured       = pFracture->isFractured() ? SW_TRUE : SW_FALSE;
        outState._dynamicBodyCount = pFracture->getDynamicBodyCount();
        outState._staticBodyCount  = pFracture->getStaticBodyCount();
        if ( const FractureAsset* const pAsset = pFracture->findAsset() )
            outState._pieceCount = pAsset->getPieceCount();
        if ( pFracture->isFractured() == false )
            return;
        // 떨어진 조각 — 앵커까지 이어지지 않은 그룹의 잎 수다. 쪼개지기 전의 한 덩어리는 세지 않는다(위에서 돌아간다).
        for ( const DestructionGroup& group : pFracture->getState().getGroups() )
        {
            if ( group._bAnchored == SW_FALSE )
                outState._detachedPieceCount += group._leafCount;
        }
    }

    void DestructionPreviewViewModel::applyImpact( Scene* pScene ) const
    {
        FractureComponent* const   pFracture = findSubject( pScene );
        const MeshComponent* const pMesh     = pFracture != nullptr ? pFracture->getOwner().getComponent<MeshComponent>() : nullptr;
        const Mesh* const          pLoaded   = pMesh != nullptr ? pMesh->getRawMesh() : nullptr;
        if ( pLoaded == nullptr )
            return;
        // 대상은 미리보기 씬의 원점에 놓인다 — 메시 경계의 가운데가 월드 가운데다.
        const float3& boundsMin = pLoaded->getLocalBoundsMin();
        const float3& boundsMax = pLoaded->getLocalBoundsMax();
        const float3  center{ ( boundsMin._x + boundsMax._x ) * 0.5f, ( boundsMin._y + boundsMax._y ) * 0.5f, ( boundsMin._z + boundsMax._z ) * 0.5f };
        pFracture->applyRadialDamageAtWorld( center, _impactRadius, _impactStrain, _impactImpulse );
    }

    void DestructionPreviewViewModel::collectOverlayLines( Scene* pScene, vector<DestructionPreviewLine>& outListLine ) const
    {
        outListLine.clear();
        const FractureComponent* const pFracture = findSubject( pScene );
        const FractureAsset* const     pAsset    = pFracture != nullptr ? pFracture->findAsset() : nullptr;
        const bool                     bDraw     = _bDrawPieces != SW_FALSE || _bDrawLinks != SW_FALSE;
        if ( pAsset == nullptr || bDraw == false )
            return;
        appendOverlayLines( *pAsset, pFracture->getPiecePoses(), &pFracture->getState(), _bDrawPieces != SW_FALSE, _bDrawLinks != SW_FALSE, outListLine );
    }

    void DestructionPreviewViewModel::appendOverlayLines( const FractureAsset& asset, vector_reference<const BoneTransform> listPose, const DestructionState* pState, bool bPieces, bool bLinks,
                                                          vector<DestructionPreviewLine>& inoutListLine )
    {
        using Internal          = DestructionPreviewViewModelInternal;
        const uint32 pieceCount = asset.getPieceCount();
        const bool   bPosed     = listPose.size() == pieceCount; // 상태를 시작하기 전에는 자세가 없다 — 쪼개기 전 자리로 그린다
        if ( bPieces )
        {
            for ( uint32 piece = 0; piece < pieceCount; ++piece )
            {
                const BoneTransform* const pPose = bPosed ? &listPose[piece] : nullptr;
                if ( pPose != nullptr && pPose->_scale._x <= 0.0f )
                    continue; // 사라진 파편
                const FracturePiece& box = asset._listPiece[piece];
                float3               arrCorner[Internal::kBoxCornerCount];
                for ( uint32 corner = 0; corner < Internal::kBoxCornerCount; ++corner )
                {
                    const float3 local{ ( corner & Internal::kArrAxisBit[0] ) != 0 ? box._boundsMax._x : box._boundsMin._x, ( corner & Internal::kArrAxisBit[1] ) != 0 ? box._boundsMax._y : box._boundsMin._y,
                                        ( corner & Internal::kArrAxisBit[2] ) != 0 ? box._boundsMax._z : box._boundsMin._z };
                    arrCorner[corner] = Internal::placePoint( asset, pPose, piece, local );
                }
                // 모서리 열둘 — 축 하나의 끝만 다른 꼭짓점 쌍이다
                for ( uint32 corner = 0; corner < Internal::kBoxCornerCount; ++corner )
                {
                    for ( const uint32 axisBit : Internal::kArrAxisBit )
                    {
                        if ( ( corner & axisBit ) == 0 )
                            inoutListLine.push_back( DestructionPreviewLine{ arrCorner[corner], arrCorner[corner | axisBit], SW_FALSE } );
                    }
                }
            }
        }
        if ( bLinks == false )
            return;
        const bool                  bStateReady = pState != nullptr && pState->isInitialized();
        const vector<FractureLink>& listLink    = asset._graph._listLink;
        for ( uint32 link = 0; link < static_cast<uint32>( listLink.size() ); ++link )
        {
            if ( bStateReady && pState->isLinkBroken( link ) )
                continue;
            const FractureLink&        item   = listLink[link];
            const BoneTransform* const pPoseA = bPosed ? &listPose[item._leafA] : nullptr;
            const BoneTransform* const pPoseB = bPosed ? &listPose[item._leafB] : nullptr;
            const bool                 bGone  = bPosed && ( pPoseA->_scale._x <= 0.0f || pPoseB->_scale._x <= 0.0f );
            if ( bGone )
                continue;
            const float3 from = Internal::placePoint( asset, pPoseA, item._leafA, asset._graph._listNode[item._leafA]._centroid );
            const float3 to   = Internal::placePoint( asset, pPoseB, item._leafB, asset._graph._listNode[item._leafB]._centroid );
            inoutListLine.push_back( DestructionPreviewLine{ from, to, SW_TRUE } );
        }
    }

    expected<string> DestructionPreviewViewModel::makeFractureOverrideText( const FractureSettings& base, int32 pieceCount, int32 seed )
    {
        const bool bFromOne = pieceCount >= 1 && seed >= 1;
        if ( bFromOne == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "The piece count and the seed start at 1" } );
        FractureSettings edited = base;
        edited._pieceCount      = static_cast<uint32>( pieceCount );
        edited._seed            = static_cast<uint64>( seed );
        if ( edited.isWithinLimits() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "The fracture settings exceed the piece limit" } );
        JSONDocument document;
        JSONFields::writeEveryField( document.makeObject(), edited );
        return document.dump();
    }

    bool DestructionPreviewViewModel::rebuildFracture()
    {
        if ( _subjectMeshPath.empty() )
        {
            _status = SW_LOCTEXT( "EditorDestruction", "NoSubject", "No destructible yet - enter a mesh path and press Spawn" );
            return false;
        }
        // `.fracture` 를 낸 원본(`raw/<x>/models/a.glb`)을 찾는다 — 손으로 둔 메시는 원본이 없어 다시 쪼갤 길이 없다.
        const AssetPaths&        paths      = editor::getSubsystem<AssetPaths>();
        const string             sourceID   = getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::findHostSubsystems() ).getIdentityRules().findImportedSource( paths.getRootFolderPath(), _subjectMeshPath );
        const optional<DiskPath> sourceDisk = sourceID.empty() ? optional<DiskPath>{} : paths.toDiskPath( sourceID );
        if ( sourceDisk.has_value() == false )
        {
            _status = SW_LOCTEXT( "EditorDestruction", "RefractureNoSource", "This mesh has no import source - only an imported model can be fractured again" );
            return false;
        }
        // 지금 해석되는 설정(폴더 규칙 + 서술 예외)에서 조각 수 · 시드만 바꾼다. 쪼개기 규칙이 없던 모델은 형식의 기본값에서 시작한다.
        ModelImportConfig config;
        ModelImportRule   rule;
        const bool        bResolved = config.loadFromFile( ModelImportConfig::makeDefaultConfigPath() ) && AssetImportPathFilter::tryResolveSourceRule( config, FileUtil::toDiskPath( sourceDisk->str() ), sourceID, rule );
        if ( bResolved == false )
        {
            _status = SW_LOCTEXT( "EditorDestruction", "RefractureRulesUnreadable", "The import rules of this model cannot be read - see the log" );
            return false;
        }
        const expected<string> overrideText = makeFractureOverrideText( rule._fracture.has_value() ? *rule._fracture : FractureSettings{}, _fracturePieceCount, _fractureSeed );
        if ( overrideText.has_value() == false )
        {
            _status = toString( overrideText.error() );
            return false;
        }
        // 서술 쓰기 · 되돌리기 단계 · 다시 임포트는 인스펙터의 Import Settings 와 같은 길이다 — 임포터의 해석이 거절하는 값은 쓰지 않는다.
        const ModelImportRule    ruleShape{};
        InspectorImportEditModel importModel;
        const bool               bWritten = importModel.refresh( sourceID ) && importModel.setOverride( XMLFields::getFieldAttributeName( ruleShape, ruleShape._fracture ), *overrideText );
        if ( bWritten == false )
        {
            _status = importModel.getError().empty() ? string( SW_LOCTEXT( "EditorDestruction", "RefractureNotWritten", "The fracture settings could not be written to the model's .meta" ) ) : importModel.getError();
            return false;
        }
        requestRespawn(); // 부서진 대상은 온전한 채로 다시 놓는다. 새 `.fracture` 가 오면 온전한 대상이 스스로 다시 받는다
        _status = SW_LOCTEXT( "EditorDestruction", "Refractured", "Fracturing again - the subject takes the new pieces when the import finishes" );
        return true;
    }
} // namespace sw::editor
