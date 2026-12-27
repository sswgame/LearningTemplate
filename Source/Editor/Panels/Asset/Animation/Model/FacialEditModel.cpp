#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/FacialEditModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Workspace/Asset/ReflectedXMLDocument.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct FacialEditModelInternal
        {
            /// @brief 리그 문서의 포즈 목록 칸입니다. 비공개 칸이라 이름을 글로 적는다 — 틀리면 `requireCodeProperty` 가 치명 오류로 멈춘다.
            static constexpr string_view kExpressionList = "_listExpression";
            static constexpr string_view kVisemeList     = "_listViseme";
            /// @brief 포즈의 열쇠 칸입니다.
            static constexpr string_view kPoseKey = SW_PROPERTY_NAME_TEXT( FacialPose, _name );
            /// @brief 붙든 자세 트랙의 프레임 수와 프레임 속도(Hz)입니다 — 두 프레임이 같은 값이라 말하는 동안 자세가 변하지 않고, 이만큼 느려(두 프레임이 2 만 초) 미리보기 도중에 트랙이 끝나지 않는다.
            static constexpr uint32  kHeldFrameCount = 2;
            static constexpr float32 kHeldFrameRate  = 0.0001f;

            static string_view getListName( FacialPoseKind kind )
            {
                return kind == FacialPoseKind::Expression ? kExpressionList : kVisemeList;
            }

            /** @brief 편집 사본 @p pRig 의 포즈 목록입니다(비공개 PROPERTY 를 도구가 읽고 쓰는 길 — `TypeInfo::requireCodeProperty`). */
            static vector<FacialPose>* editPoseList( void* pRig, FacialPoseKind kind )
            {
                return FacialRig::StaticType()->requireCodeProperty( hashed_string( getListName( kind ) ) ).getValuePointer<vector<FacialPose>>( pRig );
            }

            static void appendRows( const vector<FacialPose>& listPose, FacialPoseKind kind, vector<FacialPoseRow>& inoutListRow )
            {
                for ( size_t poseIndex = 0; poseIndex < listPose.size(); ++poseIndex )
                {
                    FacialPoseRow& row = inoutListRow.emplace_back();
                    row._name          = listPose[poseIndex]._name.c_str();
                    row._targetCount   = static_cast<uint32>( listPose[poseIndex]._listTarget.size() );
                    row._listIndex     = static_cast<uint32>( poseIndex );
                    row._kind          = kind;
                }
            }
        };
    } // namespace

    FacialEditModel::FacialEditModel()
        : _pDocument{ make_unique<ReflectedXMLDocument>() }
        , _loadedDiskPath{}
        , _listPoseRow{}
        , _listTargetRow{}
        , _body{}
        , _track{}
        , _voicePath{}
        , _listSampleWeight{}
        , _listShownViseme{}
        , _listShownWeight{}
        , _listHeldViseme{}
        , _listHeldWeight{}
        , _appliedExpression{}
        , _selectedPose{}
        , _rigVersion{ 1 }
        , _appliedRigVersion{ 0 }
        , _previewWeight{ 1.0f }
        , _appliedWeight{ 0.0f }
        , _trackTime{ 0.0f }
        , _trackViseme{ 0 }
        , _source{ FacialPreviewSource::Pose }
        , _bFaceSpeaking{ SW_FALSE }
        , _bPreviewForced{ SW_TRUE }
    {
    }

    FacialEditModel::~FacialEditModel() = default;

    void FacialEditModel::setDocumentEditRecorder( const DocumentEditRecorder& recorder )
    {
        _pDocument->setDocumentEditRecorder( recorder );
        EditorDocumentModel<FacialDocument>::setDocumentEditRecorder( recorder );
    }

    string FacialEditModel::captureText() const
    {
        return _pDocument->getText();
    }

    bool FacialEditModel::applyText( string_view text )
    {
        if ( _pDocument->applyText( text ) == false )
            return false;
        refreshAfterTextChange();
        return true;
    }

    bool FacialEditModel::saveDocument( AssetWriter& writer )
    {
        // 런타임 로더가 못 읽는 글은 쓰지 않는다 — 이 창의 읽기도 같은 로더를 거쳐 그 파일을 다시 열지 못한다. 까닭은 로더가 로그에 남긴다.
        FacialRig probe;
        if ( isEditable() && probe.loadFromDetachedText( _pDocument->getText(), "facial rig to save" ) == false )
        {
            _status = SW_LOCTEXT( "EdFacial", "RigInvalid", "The facial rig breaks a rule - see the log" );
            return false;
        }
        if ( _pDocument->saveToFile( writer, _loadedDiskPath ) == false )
        {
            _status = SW_LOCTEXT( "EdFacial", "SaveFailed", "The facial rig could not be saved - see the log" );
            return false;
        }
        _status = SW_LOCKEY( "EdStatus", "Saved" );
        return true;
    }

    bool FacialEditModel::isEditable() const
    {
        return _pDocument->isEditable();
    }

    ToolAssetLoadResult FacialEditModel::readDocument( string_view path, FacialDocument& outStaged, string& outStatus ) const
    {
        const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( path );
        if ( diskPath.has_value() == false || FileUtil::readTextFile( *diskPath, outStaged._text ).has_value() == false )
        {
            outStatus = SW_LOCTEXT( "EdFacial", "ReadFailed", "The facial rig file could not be read" );
            return ToolAssetLoadResult::Malformed;
        }
        // 런타임 로더로 한 번 읽어 본다(모르는 칸 · 겹친 포즈 이름 · 깜빡임 간격). 못 읽는 리그는 열지 않는다 — 까닭은 로더가 로그에 남긴다.
        FacialRig probe;
        if ( probe.loadFromDetachedText( outStaged._text, path ) == false )
        {
            outStatus = SW_LOCTEXT( "EdFacial", "RigInvalid", "The facial rig breaks a rule - see the log" );
            return ToolAssetLoadResult::Malformed;
        }
        outStaged._diskPath = *diskPath;
        return ToolAssetLoadResult::Loaded;
    }

    void FacialEditModel::applyDocument( string_view path, FacialDocument&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _loadedDiskPath = std::move( staged._diskPath );
        // 편집 사본을 열지 못하면 비운다 — 앞 리그의 사본이 새 경로에 저장되지 않게 한다.
        const expected<void> opened = _pDocument->load( *FacialRig::StaticType(), staged._text, path );
        if ( opened.has_value() == false )
        {
            _pDocument->clear();
            SW_LOG_WARNING_ID( "FacialEditModel.EditCopyNotRead", "Facial Rig panel cannot edit '%#': %#", path, opened.error() );
        }
        _selectedPose.clear();
        _bPreviewForced = SW_TRUE; // 고른 포즈가 없어졌다. 트랙 미리보기는 새 리그로 이어 간다
        refreshAfterTextChange();
        _status = SW_LOCKEY( "EdStatus", "Loaded" );
    }

    const string& FacialEditModel::getBaseID() const
    {
        return _pDocument->getBaseID();
    }

    hashed_string FacialEditModel::findHiddenProperty() const
    {
        if ( _selectedPose.isActiveInRange( _listPoseRow.size() ) == false )
            return {};
        const FacialPoseRow& row = _listPoseRow[static_cast<size_t>( _selectedPose.get() )];
        return _pDocument->isInheritedItem( FacialEditModelInternal::getListName( row._kind ), row._listIndex ) ? hashed_string( FacialEditModelInternal::kPoseKey ) : hashed_string{};
    }

    const FacialRig* FacialEditModel::findRig() const
    {
        return static_cast<const FacialRig*>( _pDocument->getInstance() );
    }

    void FacialEditModel::refreshAfterTextChange()
    {
        ++_rigVersion;
        _listPoseRow.clear();
        const FacialRig* const pRig = findRig();
        if ( pRig != nullptr )
        {
            FacialEditModelInternal::appendRows( pRig->getExpressions(), FacialPoseKind::Expression, _listPoseRow );
            FacialEditModelInternal::appendRows( pRig->getVisemes(), FacialPoseKind::Viseme, _listPoseRow );
        }
        if ( _selectedPose.isActiveInRange( _listPoseRow.size() ) == false )
            _selectedPose.clear();
        refreshTargetRows();
    }

    void FacialEditModel::refreshTargetRows()
    {
        _listTargetRow.clear();
        const FacialPose* const pPose = static_cast<const FacialPose*>( editSelectedPose() );
        if ( pPose == nullptr )
            return;
        for ( const FacialTargetWeight& target : pPose->_listTarget )
        {
            FacialTargetRow& row = _listTargetRow.emplace_back();
            row._target          = target._target.c_str();
            row._weight          = target._weight;
        }
    }

    void FacialEditModel::togglePose( int32 rowIndex )
    {
        if ( _selectedPose.isSelected( rowIndex ) )
            _selectedPose.clear();
        else
            _selectedPose.select( rowIndex );
        // 트랙을 문지르거나 음성을 말하던 얼굴은 다음 `applyPreview` 가 멈추고 고른 포즈를 건다.
        _bPreviewForced = SW_TRUE;
        _source         = FacialPreviewSource::Pose;
        refreshTargetRows();
    }

    void* FacialEditModel::editSelectedPose()
    {
        void* const pRig = _pDocument->getInstance();
        if ( pRig == nullptr || _selectedPose.isActiveInRange( _listPoseRow.size() ) == false )
            return nullptr;
        const FacialPoseRow&      row   = _listPoseRow[static_cast<size_t>( _selectedPose.get() )];
        vector<FacialPose>* const pList = FacialEditModelInternal::editPoseList( pRig, row._kind );
        return row._listIndex < pList->size() ? &( *pList )[row._listIndex] : nullptr;
    }

    const TypeInfo* FacialEditModel::getPoseType()
    {
        return FacialPose::StaticType();
    }

    void FacialEditModel::commitPoseProperty( const PropertyInfo& property )
    {
        const void* const pPose = editSelectedPose();
        if ( pPose == nullptr )
            return;
        const FacialPoseRow row = _listPoseRow[static_cast<size_t>( _selectedPose.get() )]; // 값으로 든다 — 아래에서 표를 다시 채운다
        if ( _pDocument->commitItemProperty( FacialEditModelInternal::getListName( row._kind ), row._listIndex, pPose, *getPoseType(), property ) )
            refreshAfterTextChange(); // 같은 글이면 바뀐 것이 없다
    }

    void FacialEditModel::duplicateSelectedPose()
    {
        if ( editSelectedPose() == nullptr )
            return;
        const FacialPoseRow row = _listPoseRow[static_cast<size_t>( _selectedPose.get() )];
        if ( _pDocument->duplicateItem( FacialEditModelInternal::getListName( row._kind ), row._listIndex, FacialEditModelInternal::kPoseKey ) == false )
            return;
        refreshAfterTextChange();
        _selectedPose.select( _selectedPose.get() + 1 ); // 복사본은 같은 목록의 바로 뒤라 표에서도 다음 줄이다
        refreshTargetRows();
    }

    bool FacialEditModel::canRemoveSelectedPose() const
    {
        if ( _selectedPose.isActiveInRange( _listPoseRow.size() ) == false )
            return false;
        const FacialPoseKind kind          = _listPoseRow[static_cast<size_t>( _selectedPose.get() )]._kind;
        uint32               sameKindCount = 0;
        for ( const FacialPoseRow& row : _listPoseRow )
        {
            if ( row._kind == kind )
                ++sameKindCount;
        }
        return sameKindCount >= 2;
    }

    void FacialEditModel::removeSelectedPose()
    {
        if ( canRemoveSelectedPose() == false )
            return;
        const FacialPoseRow row = _listPoseRow[static_cast<size_t>( _selectedPose.get() )];
        if ( _pDocument->removeItem( FacialEditModelInternal::getListName( row._kind ), row._listIndex ) == false )
            return;
        _selectedPose.clear();
        refreshAfterTextChange();
    }

    void FacialEditModel::setTargetWeight( uint32 targetIndex, float32 weight )
    {
        FacialPose* const pPose = static_cast<FacialPose*>( editSelectedPose() );
        if ( pPose == nullptr || targetIndex >= pPose->_listTarget.size() )
            return;
        pPose->_listTarget[targetIndex]._weight = weight;
        commitPoseProperty( getPoseType()->requireCodeProperty( SW_PROPERTY_NAME( FacialPose, _listTarget ).get() ) );
    }

    void FacialEditModel::clearAppliedPreview()
    {
        _listHeldViseme.clear();
        _listHeldWeight.clear();
        _appliedExpression = hashed_string{};
        _appliedWeight     = 0.0f;
        _appliedRigVersion = 0;
        _bFaceSpeaking     = SW_FALSE;
        _bPreviewForced    = SW_TRUE;
        if ( _source == FacialPreviewSource::Voice )
            _source = FacialPreviewSource::Pose; // 새 머리는 말하고 있지 않다
    }

    void FacialEditModel::resetForNewScene()
    {
        _body.resetForNewScene(); // 새 씬에는 머리가 없다
        clearAppliedPreview();
    }

    void FacialEditModel::commitBodyPrefabPath()
    {
        _body.commitInputPath(); // 다음 그리기가 머리를 다시 놓는다
    }

    SkeletalMeshComponent* FacialEditModel::findBodyMesh( Scene* pScene ) const
    {
        GameObject* const pBody = EditorSceneUtil::findObjectInScene( pScene, _body.getObject() );
        return pBody != nullptr ? pBody->getComponent<SkeletalMeshComponent>() : nullptr;
    }

    FacialAnimationComponent* FacialEditModel::findFace( Scene* pScene ) const
    {
        GameObject* const pBody = EditorSceneUtil::findObjectInScene( pScene, _body.getObject() );
        return pBody != nullptr ? pBody->getComponent<FacialAnimationComponent>() : nullptr;
    }

    void FacialEditModel::syncPreview( Scene* pScene )
    {
        if ( pScene == nullptr || _body.getActivePath().empty() )
            return;
        GameObjectManager* const pManager = pScene->getObjectManager();
        if ( pManager == nullptr )
            return;
        if ( _body.isRespawnPending() )
        {
            clearAppliedPreview(); // 새 머리에는 걸어 둔 리그도 포즈도 없다
            const expected<GameObject*> spawned = _body.respawn( *pManager );
            if ( spawned.has_value() == false )
            {
                _status = SW_LOCKEYFORMAT( "EdStatus", "PreviewPrefabSpawnFailed", TextArgumentList().addText( "path", _body.getActivePath() ) );
                return;
            }
            GameObject* const            pSpawned = *spawned; // 경로가 비지 않았으니(맨 위 검사) 값은 널이 아니다
            SkeletalMeshComponent* const pMesh    = pSpawned->getComponent<SkeletalMeshComponent>();
            if ( pMesh == nullptr )
            {
                _status = SW_LOCFORMAT( "EdFacial", "BodyHasNoSkeletalMesh", "{path} has no skeletal mesh on its root - a facial rig moves the morph targets of one", TextArgumentList().addText( "path", _body.getActivePath() ) );
                return;
            }
            pMesh->setVisibilityBasedTickOption( VisibilityBasedAnimationTickOption::AlwaysTickPose ); // 모프 가중치는 포즈 단계가 낸다 — 고른 프리팹과 상관없이 화면 밖 판정에 쉬지 않게 한다
            FacialAnimationComponent* pFace = pSpawned->getComponent<FacialAnimationComponent>();
            if ( pFace == nullptr )
                pFace = pSpawned->addComponent<FacialAnimationComponent>();
            if ( pFace == nullptr )
            {
                _status = SW_LOCTEXT( "EdFacial", "FaceNotAdded", "The facial animation component could not be added to the preview head" );
                return;
            }
            // 머리의 리그 경로를 비운다 — 리그의 주인은 열린 문서 하나다. 경로가 남으면 그 파일을 다시 읽을 때(저장 · 바깥 편집)마다 얼굴이 디스크의 리그로 바꾸고 건 표정을 0 으로 되돌린다.
            pFace->setFacialRigPath( string_view{} );
            // 깜빡임 · 사카드는 끈다 — 고른 포즈의 값이 시간에 흔들리지 않게 한다.
            pFace->setAutoBlink( false );
            pFace->setSaccades( false );
            _status = SW_LOCTEXT( "EdFacial", "HeadPlaced", "Head placed - pick a pose or scrub a viseme track to preview" );
        }
        FacialAnimationComponent* const pFace = findFace( pScene );
        if ( pFace == nullptr )
            return;
        applyRig( *pFace );
        applyPreview( *pFace );
    }

    void FacialEditModel::applyRig( FacialAnimationComponent& face )
    {
        if ( _appliedRigVersion == _rigVersion )
            return;
        _appliedRigVersion = _rigVersion; // 못 읽는 글도 같은 판을 프레임마다 다시 읽지 않는다
        // 미리보기는 편집 중인 원문이다(저장한 파일이 아니다) — 런타임 로더로 읽은 사본을 얼굴에 건다.
        const shared_ptr<FacialRig> pRig = make_shared<FacialRig>();
        if ( isEditable() == false || pRig->loadFromDetachedText( _pDocument->getText(), "facial preview" ) == false )
        {
            _status = SW_LOCTEXT( "EdFacial", "RigNotPreviewed", "The edited rig cannot be read (see the log) - the preview keeps the last rig that could" );
            return;
        }
        // 붙든 자세는 새 리그로 다시 건다(`applyPreview`). 먼저 멈춘다 — 새 리그에서 빠진 비즘을 얼굴이 경고로 알리는 것은 음성 트랙의 몫이다.
        if ( _bFaceSpeaking == SW_TRUE && _source != FacialPreviewSource::Voice )
        {
            face.stopSpeaking();
            _bFaceSpeaking = SW_FALSE;
        }
        face.setFacialRig( pRig );
        _bPreviewForced = SW_TRUE; // 새 리그는 표정 가중치를 0 으로 되돌린다
    }

    void FacialEditModel::applyPreview( FacialAnimationComponent& face )
    {
        if ( _source == FacialPreviewSource::Voice )
            return; // 얼굴이 음성을 말하는 동안은 건드리지 않는다
        // 이번에 보일 것: 표정 하나(이름 · 가중치)와 붙들 비즘 자세(이름 · 가중치).
        hashed_string expression{};
        float32       expressionWeight = 0.0f;
        _listShownViseme.clear();
        _listShownWeight.clear();
        const FacialRig* const pRig         = findRig();
        const bool             bPoseChosen  = _source == FacialPreviewSource::Pose && _selectedPose.isActiveInRange( _listPoseRow.size() );
        const bool             bTrackChosen = _source == FacialPreviewSource::Track && pRig != nullptr;
        if ( bPoseChosen )
        {
            const FacialPoseRow& row = _listPoseRow[static_cast<size_t>( _selectedPose.get() )];
            if ( row._kind == FacialPoseKind::Expression )
            {
                expression       = hashed_string( string_view{ row._name } );
                expressionWeight = _previewWeight;
            }
            else
            {
                _listShownViseme.push_back( hashed_string( string_view{ row._name } ) );
                _listShownWeight.push_back( _previewWeight );
            }
        }
        else if ( bTrackChosen )
        {
            // 리그에 없는 비즘은 싣지 않는다 — 얼굴은 그런 비즘마다 경고를 남기는데 문지를 때마다 되풀이된다.
            const size_t visemeCount = MathUtil::min( _track._listViseme.size(), _listSampleWeight.size() );
            for ( size_t visemeIndex = 0; visemeIndex < visemeCount; ++visemeIndex )
            {
                if ( pRig->findVisemeIndex( _track._listViseme[visemeIndex] ).has_value() == false )
                    continue;
                _listShownViseme.push_back( _track._listViseme[visemeIndex] );
                _listShownWeight.push_back( _listSampleWeight[visemeIndex] );
            }
        }

        const bool bSameExpression = expression == _appliedExpression && expressionWeight == _appliedWeight;
        const bool bSameHold       = _listShownViseme == _listHeldViseme && _listShownWeight == _listHeldWeight;
        const bool bSamePreview    = bSameExpression && bSameHold;
        if ( _bPreviewForced == SW_FALSE && bSamePreview )
            return;
        _bPreviewForced = SW_FALSE;

        const bool bOtherExpression = _appliedExpression.empty() == false && ( _appliedExpression == expression ) == false;
        if ( bOtherExpression )
            (void)face.setExpressionWeight( _appliedExpression, 0.0f ); // 리그에서 빠진 표정이면 건 것도 없다
        if ( expression.empty() == false )
            (void)face.setExpressionWeight( expression, expressionWeight ); // 얼굴의 리그에 없는 이름(읽지 못한 편집)이면 걸리지 않는다
        _appliedExpression = expression;
        _appliedWeight     = expressionWeight;

        if ( _listShownViseme.empty() )
        {
            if ( _bFaceSpeaking == SW_TRUE )
                face.stopSpeaking();
            _bFaceSpeaking = SW_FALSE;
        }
        else
        {
            VisemeTrack held;
            held._listViseme = _listShownViseme;
            held._frameRate  = FacialEditModelInternal::kHeldFrameRate;
            for ( uint32 frameIndex = 0; frameIndex < FacialEditModelInternal::kHeldFrameCount; ++frameIndex )
            {
                for ( const float32 weight : _listShownWeight )
                {
                    held._listWeight.push_back( weight );
                }
            }
            face.speakTrack( held );
            _bFaceSpeaking = SW_TRUE;
        }
        _listHeldViseme = _listShownViseme;
        _listHeldWeight = _listShownWeight;
    }

    const FacialPose* FacialEditModel::findShownPose() const
    {
        const FacialRig* const pRig = findRig();
        if ( pRig == nullptr )
            return nullptr;
        if ( _source == FacialPreviewSource::Pose && _selectedPose.isActiveInRange( _listPoseRow.size() ) )
        {
            const FacialPoseRow&      row      = _listPoseRow[static_cast<size_t>( _selectedPose.get() )];
            const vector<FacialPose>& listPose = row._kind == FacialPoseKind::Expression ? pRig->getExpressions() : pRig->getVisemes();
            return row._listIndex < listPose.size() ? &listPose[row._listIndex] : nullptr;
        }
        const bool bTrackViseme = _source == FacialPreviewSource::Track && 0 < _trackViseme && _trackViseme < _track.getVisemeCount();
        if ( bTrackViseme == false )
            return nullptr;
        const optional<uint32> visemeIndex = pRig->findVisemeIndex( _track._listViseme[_trackViseme] );
        return visemeIndex.has_value() ? &pRig->getVisemes()[*visemeIndex] : nullptr;
    }

    bool FacialEditModel::tryGetPreviewMorphWeight( Scene* pScene, float32& outWeight ) const
    {
        const FacialPose* const            pPose     = findShownPose();
        const SkeletalMeshComponent* const pMesh     = findBodyMesh( pScene );
        const bool                         bNoTarget = pPose == nullptr || pPose->_listTarget.empty();
        if ( bNoTarget || pMesh == nullptr )
            return false;
        const optional<uint32> targetIndex = pMesh->findMorphTargetIndex( pPose->_listTarget[0]._target );
        if ( targetIndex.has_value() == false || *targetIndex >= pMesh->getMorphWeights().size() )
            return false;
        outWeight = pMesh->getMorphWeights()[*targetIndex];
        return true;
    }

    void FacialEditModel::loadVoiceTrack()
    {
        // 트랙은 음성 곁의 임포트 산출물이다 — 음성 폴더(`voice/`) 밖의 소리는 트랙이 없어 경로가 빈다.
        const string trackPath = VisemeTrack::makePathForAudio( _voicePath );
        VisemeTrack  track;
        if ( trackPath.empty() || track.loadFromAsset( AssetID{ trackPath } ) == false )
        {
            _status = SW_LOCFORMAT( "EdFacial", "TrackNotRead", "No viseme track could be read for {path} - the voice must be imported from a voice folder", TextArgumentList().addText( "path", _voicePath ) );
            return;
        }
        _track = std::move( track );
        setTrackTime( 0.0f );
        _status = SW_LOCFORMAT( "EdFacial", "TrackLoaded", "Viseme track read: {frameCount} frames", TextArgumentList().addInteger( "frameCount", static_cast<int64>( _track.getFrameCount() ) ) );
    }

    void FacialEditModel::speakVoice( Scene* pScene )
    {
        FacialAnimationComponent* const pFace = findFace( pScene );
        if ( pFace == nullptr )
            return;
        if ( _appliedExpression.empty() == false )
            (void)pFace->setExpressionWeight( _appliedExpression, 0.0f ); // 리그에서 빠진 표정이면 건 것도 없다
        _appliedExpression = hashed_string{};
        _appliedWeight     = 0.0f;
        _listHeldViseme.clear();
        _listHeldWeight.clear();
        if ( pFace->speak( AssetID{ _voicePath } ) == false )
        {
            // `speak` 은 앞 말하기를 멈추고 시작한다 — 지면 얼굴은 말하지 않는다. 다음 `applyPreview` 가 고른 것을 다시 건다.
            _bFaceSpeaking  = SW_FALSE;
            _bPreviewForced = SW_TRUE;
            _status         = SW_LOCFORMAT( "EdFacial", "VoiceNotSpoken", "{path} could not be spoken - see the log", TextArgumentList().addText( "path", _voicePath ) );
            return;
        }
        // 얼굴이 말하는 중이다 — 포즈를 고르거나 트랙을 문지르면 `applyPreview` 가 멈추고 그것을 건다.
        _bFaceSpeaking = SW_TRUE;
        _source        = FacialPreviewSource::Voice;
        _status        = SW_LOCTEXT( "EdFacial", "Speaking", "Speaking the voice" );
    }

    void FacialEditModel::setTrackTime( float32 seconds )
    {
        if ( _track.getFrameCount() == 0 )
            return;
        _trackTime      = MathUtil::clamp( seconds, 0.0f, _track.getDuration().toSecondsFloat32() );
        _source         = FacialPreviewSource::Track;
        _bPreviewForced = SW_TRUE; // 음성을 말하던 얼굴이면 멈추고 이 시각의 자세를 건다
        // 트랙의 끝 시각은 소리가 끝난 자리라 모두 0 이다. 재생 막대의 끝에서는 마지막 프레임의 입 모양을 보인다(마지막 프레임 뒤는 어차피 그 값이다).
        const float32 lastFrameTime = static_cast<float32>( _track.getFrameCount() - 1 ) / _track._frameRate;
        _track.sample( MathUtil::min( _trackTime, lastFrameTime ), _listSampleWeight );
        // 트랙의 첫 비즘은 무음이다 — 그 뒤에서 가장 큰 것을 고른다.
        _trackViseme       = 0;
        float32 bestWeight = 0.0f;
        for ( size_t visemeIndex = 1; visemeIndex < _listSampleWeight.size(); ++visemeIndex )
        {
            if ( _listSampleWeight[visemeIndex] > bestWeight )
            {
                bestWeight   = _listSampleWeight[visemeIndex];
                _trackViseme = static_cast<uint32>( visemeIndex );
            }
        }
    }

    const utf8* FacialEditModel::getTrackVisemeName() const
    {
        return _trackViseme < _track.getVisemeCount() ? _track._listViseme[_trackViseme].c_str() : "";
    }
} // namespace sw::editor
