#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterPreviewViewModel.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPreviewViewport.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerGeometryUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Character/Socket/ResolvedSocketTable.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorViewModel.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterBodyDynamicsComponent.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCharacterPreviewViewModelField{};
        template <>
        constexpr PrivateField<&CharacterBodyDynamicsComponent::_wipeEvent> kCharacterPreviewViewModelField<struct WipeEvent>{};
        template <>
        constexpr PrivateField<&CharacterAppearanceComponent::MeshAssembly::_fitResultRevision> kCharacterPreviewViewModelField<struct FitResultRevision>{};
    } // namespace

    /** @class SocketPreviewPose @brief 미리보기 몸의 포즈 뼈 배열과 풀어 둔 소켓 표를 쥡니다. 패널 하나가 하나 쥐고 프레임마다 쓴다.
     *  소켓 축(`gatherSocketAxes`)과 기즈모 자리(`tryGetSocketGizmoFrame`)가 같은 포즈를 쓰고, 표는 소켓 표 세대와 뼈 이름 · 부모가 같으면 다시 풀지 않는다. */
    class SocketPreviewPose
    {
    public:
        SocketPreviewPose();

        /**
         * @brief 몸의 지금 포즈를 뼈 배열에 옮깁니다. 스켈레톤의 뼈 이름 · 부모가 지난번과 다르면 바인드 뼈를 다시 만들고 풀어 둔 표를 버립니다.
         * @details 포즈가 아직 없으면 바인드 포즈 그대로 둔다(정상).
         */
        void refreshPose( const SkeletalMeshComponent& unit );
        /**
         * @brief 소켓 표 @p sockets(세대 @p revision)를 푼 표를 준비합니다. 세대 · 뼈가 지난번과 같으면 다시 풀지 않습니다.
         * @return 풀렸으면 true 입니다. 모르는 부모 본 같은 편집 오류면 false 이고 이유는 `getResolveError` 입니다(같은 입력의 오류도 다시 풀지 않고 그대로 낸다).
         */
        [[nodiscard]] bool resolve( const SocketSet& sockets, uint32 revision );

        /** @brief 몸의 지금 포즈(`refreshPose` 가 옮긴 것)입니다. */
        const CharacterBoneArray& getPoseBones() const { return _poseBones; }
        /** @brief `resolve` 가 푼 표입니다(`resolve` 가 true 일 때만 뜻이 있다). */
        const ResolvedSocketTable& getTable() const { return _table; }
        /** @brief `resolve` 가 false 였을 때의 이유입니다. */
        const string& getResolveError() const { return _resolveError; }

    private:
        /** @brief 뼈 배열 @p bones 의 뼈 이름 · 부모가 @p skeleton 과 같으면 true 입니다(행렬은 보지 않는다 — 표는 이름 · 부모만 쓴다). */
        static bool isSameBones( const CharacterBoneArray& bones, const Skeleton& skeleton );

    private:
        CharacterBoneArray  _bindBones;
        CharacterBoneArray  _poseBones;
        ResolvedSocketTable _table;
        string              _resolveError;
        uint32              _resolvedRevision;
        uint8               _bTableValid : 1; ///< `_table` · `_resolveError` 가 `_resolvedRevision` 와 지금 뼈로 푼 결과다
        uint8               _bResolved   : 1; ///< 그 풀이가 성공했다
    };

    namespace
    {
        struct CharacterPreviewViewModelInternal
        {
            static constexpr uint32 kMatrixElementCount = 16; ///< `float4x4` 의 칸 수(기즈모가 옮겼는지 칸마다 견준다)

            static constexpr float32 kSocketAxisLength         = 0.08f; ///< 미리보기 소켓 축 길이(m)
            static constexpr float32 kSelectedSocketAxisLength = 0.18f; ///< 고른 소켓의 축 길이(m)
            static constexpr float32 kSocketAxisAlpha          = 0.6f;  ///< 고르지 않은 소켓 축의 알파
            static constexpr float32 kPenetrationMarkLength    = 0.01f; ///< 관통 점 십자의 한 팔 길이(m)
            static constexpr float32 kPickMarkLength           = 0.02f; ///< 집은 자리 십자의 한 팔 길이(m)
            static constexpr uint32  kHighlightTriangleBudget  = 4000;  ///< 강조 구간 윤곽으로 긋는 삼각형 상한(넘으면 고르게 건너뛴다 — 큰 몸에서 프레임을 지키려고)
            static constexpr float4  kPenetrationColor{ 1.0f, 0.2f, 0.2f, 1.0f };

            /** @brief 오브젝트가 그리는 메시입니다(메시 컴포넌트 — 스켈레탈이면 그 사본). 없으면 nullptr 입니다. */
            static const Mesh* findPickMesh( const GameObject& object )
            {
                const MeshComponent* pMesh = object.getComponent<MeshComponent>();
                return pMesh != nullptr ? pMesh->getRawMesh() : nullptr;
            }
            /** @brief 집기 오브젝트들의 메시 정점 수 합입니다(감시 값 — 부품이 빠지거나 몸이 다시 구워지면 바뀐다). */
            static uint32 countPickVertices( const vector<const GameObject*>& listObject )
            {
                uint32 count = 0;
                for ( const GameObject* pObject : listObject )
                {
                    const Mesh* pMesh = findPickMesh( *pObject );
                    count += pMesh != nullptr ? pMesh->getVertexCount() : 0u;
                }
                return count;
            }

            /**
             * @brief 오브젝트의 메시 @p pMesh 를 지금 포즈로 월드에 옮긴 표면을 `inoutListSurface[inoutUsedCount]` 에 둡니다(`BodySurfacePick::refresh`). 스켈레탈 유닛이면 그 스킨 팔레트로 스키닝한다.
             * @details 앞 프레임의 표면 칸을 다시 쓴다(입력이 같으면 다시 스키닝하지 않는다). @p listVertexMask 가 비지 않았으면 0 이 아닌 정점만 옮긴다.
             * @return CPU 정점을 못 얻었거나 씬 컴포넌트가 없으면 nullptr 이고 그 칸은 쓰지 않은 채로 둔다.
             */
            static BodySurfacePick* appendPickSurface( const GameObject& object, const Mesh* pMesh, const vector<uint8>& listVertexMask, vector<BodySurfacePick>& inoutListSurface,
                                                       size_t& inoutUsedCount )
            {
                const SceneComponent* pScene = object.getPrimarySceneComponent();
                if ( pMesh == nullptr || pScene == nullptr )
                    return nullptr;
                if ( inoutUsedCount == inoutListSurface.size() )
                    inoutListSurface.emplace_back();
                BodySurfacePick& surface = inoutListSurface[inoutUsedCount];
                // 스킨 없는 부품(그리기용으로 읽은 파일)은 CPU 정점을 놓는다 — 집으려면 쥐도록 요청한다(놓았으면 파일을 다시 읽는다).
                // 메시 캐시는 약한 참조라 읽은 메시는 표면이 쥔다(`_pKeptMesh`): 보는 칸이 표면보다 먼저 사라지지 않고, 윤곽을 켠 동안 프레임마다 다시 읽지 않는다.
                if ( pMesh->getCPUAccess() == MeshCPUAccess::Keep )
                {
                    surface._pKeptMesh.reset();
                }
                else
                {
                    const bool bHeld = surface._pKeptMesh != nullptr && surface._pKeptMesh->getSourceAsset().str() == pMesh->getSourceAsset().str();
                    if ( bHeld == false )
                        surface._pKeptMesh = MeshCache::load( pMesh->getSourceAsset().str(), MeshCPUAccess::Keep );
                    pMesh = surface._pKeptMesh.get();
                }
                if ( pMesh == nullptr || pMesh->getVertexCount() == 0 )
                    return nullptr;
                const vector<float4x4>       listNoPalette{}; // 단단한 부품 — 스키닝하지 않는다
                const vector<float32>        listNoWeight{};  // 유닛이 없으면 모프 가중치가 없다
                const SkeletalMeshComponent* pUnit = object.getComponent<SkeletalMeshComponent>();
                surface.refresh( *pMesh, pUnit != nullptr ? pUnit->getMorphWeights() : listNoWeight, pUnit != nullptr ? pUnit->getSkinPalette() : listNoPalette, pScene->getWorldMatrix(),
                                 listVertexMask );
                ++inoutUsedCount;
                return &surface;
            }

            /** @brief 드라이브가 고른 구간 · 고른 구간의 삼각형 꼭짓점 번호(셋씩)를 모읍니다. 구간 · 인덱스는 CPU 정점을 놓은 메시에도 있다. */
            static void collectMarkedCorners( const Mesh& mesh, const BodyCustomizationViewState& state, const optional<uint32> selectedRow, vector<uint32>& outListCorner )
            {
                outListCorner.clear();
                const vector<uint32>& listIndex = mesh.getIndices();
                for ( const MeshSection& section : mesh.getSections() )
                {
                    const optional<uint32> row       = BodyCustomizationViewModel::findSectionRow( state, section._name );
                    const bool             bRowKnown = row.has_value() && *row < state._listSection.size();
                    const bool             bMarked   = bRowKnown && ( state._listSection[*row]._bHighlighted != SW_FALSE || selectedRow == *row );
                    if ( bMarked == false )
                        continue;
                    // 큰 메시는 삼각형을 고르게 건너뛴다.
                    const uint32 triangleCount = section._indexCount / 3u;
                    const uint32 stride        = triangleCount > kHighlightTriangleBudget ? triangleCount / kHighlightTriangleBudget + 1u : 1u;
                    for ( uint32 triangle = 0; triangle < triangleCount; triangle += stride )
                    {
                        const uint32 first = section._firstIndex + triangle * 3u;
                        if ( first + 2u >= listIndex.size() )
                            break;
                        outListCorner.push_back( listIndex[first] );
                        outListCorner.push_back( listIndex[first + 1u] );
                        outListCorner.push_back( listIndex[first + 2u] );
                    }
                }
            }
        };
    } // namespace

    SocketPreviewPose::SocketPreviewPose()
        : _bindBones{}
        , _poseBones{}
        , _table{}
        , _resolveError{}
        , _resolvedRevision{ 0 }
        , _bTableValid{ SW_FALSE }
        , _bResolved{ SW_FALSE }
    {
    }

    bool SocketPreviewPose::isSameBones( const CharacterBoneArray& bones, const Skeleton& skeleton )
    {
        const uint32 boneCount = skeleton.getBoneCount();
        if ( bones.getBoneCount() != boneCount )
            return false;
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const SkeletonBone& bone        = skeleton.getBone( boneIndex );
            const bool          bSameName   = bones._listName[boneIndex] == bone._name;
            const bool          bSameParent = bones._listParent[boneIndex] == bone._parentIndex;
            if ( bSameName == false || bSameParent == false )
                return false;
        }
        return true;
    }

    void SocketPreviewPose::refreshPose( const SkeletalMeshComponent& unit )
    {
        const Skeleton& skeleton = unit.getSkeleton();
        if ( isSameBones( _bindBones, skeleton ) == false )
        {
            CharacterPoseUtil::makeBindBones( skeleton, _bindBones );
            _poseBones   = _bindBones;
            _bTableValid = SW_FALSE;
        }
        if ( CharacterPoseUtil::copyUnitPose( unit, _poseBones ) == false )
            _poseBones._listModel = _bindBones._listModel; // 포즈가 아직 없으면 바인드 포즈 그대로 둔다(정상)
    }

    bool SocketPreviewPose::resolve( const SocketSet& sockets, uint32 revision )
    {
        if ( _bTableValid == SW_TRUE && _resolvedRevision == revision )
            return _bResolved == SW_TRUE;
        ValidationContext issues;
        _table.beginResolve();
        const bool bResolved = _table.addUnit( hashed_string{}, 0, sockets, _bindBones, nullptr, issues );
        _table.endResolve();
        _resolveError     = bResolved ? string{} : issues.joinMessages();
        _resolvedRevision = revision;
        _bResolved        = bResolved ? SW_TRUE : SW_FALSE;
        _bTableValid      = SW_TRUE;
        return bResolved;
    }

    CharacterPreviewViewModel::CharacterPreviewViewModel( CharacterEditorViewModel& document )
        : _document{ document }
        , _state{}
        , _bodyState{}
        , _previewBody{}
        , _gizmoProxy{}
        , _placedGizmoWorld{}
        , _previewBodyRevision{ 0 }
        , _previewDatabaseRevision{ 0 }
        , _seenFitRevision{ 0 }
        , _bodyHighlightDrive{ constant::InvalidIndex::kUint32 }
        , _bodySelectedSection{}
        , _picking{}
        , _socketResolveError{}
        , _socketFrame{ make_unique<SocketPreviewPose>() }
        , _thumbnailCapturePreset{}
        , _thumbnailCaptureTicket{ 0 }
        , _bPreviewBodyDressed{ SW_FALSE }
        , _bGizmoPlaced{ SW_FALSE }
        , _bRigPreview{ SW_FALSE }
    {
    }

    CharacterPreviewViewModel::~CharacterPreviewViewModel() = default;

    void CharacterPreviewViewModel::resetGameObjects()
    {
        _previewBody         = GameObjectHandle{};
        _bPreviewBodyDressed = SW_FALSE;
        _gizmoProxy          = GameObjectHandle{}; // 창을 닫았다 다시 열면 새 씬이다 — 앞 씬의 표시 오브젝트 핸들이 새 씬의 다른 오브젝트로 풀리지 않게
        _bGizmoPlaced        = SW_FALSE;
    }

    CharacterPreviewViewModel::BodyPicking::BodyPicking()
        : _listObject{}
        , _listPart{}
        , _listSurface{}
        , _listOutlineSurface{}
        , _placedLayer{}
        , _marker{}
        , _hitCount{ 0 }
        , _bActive{ SW_FALSE }
        , _bDragging{ SW_FALSE }
    {
    }

    void CharacterPreviewViewModel::BodyPicking::releaseSurfaces()
    {
        _listSurface.clear();
        _listOutlineSurface.clear();
    }

    void CharacterPreviewViewModel::BodyPicking::startSection()
    {
        stop();
        _bActive = SW_TRUE;
    }

    void CharacterPreviewViewModel::BodyPicking::startLayer( uint32 layerIndex, const hashed_string& layer )
    {
        stop();
        _bActive     = SW_TRUE;
        _placedLayer = PlacedLayer{ layerIndex, layer };
    }

    void CharacterPreviewViewModel::BodyPicking::stop()
    {
        _bActive   = SW_FALSE;
        _bDragging = SW_FALSE; // 끄는 중에 Esc 로 끄면 단추를 놓는 것을 받을 그리기가 없다
        _placedLayer.reset();
    }

    void CharacterPreviewViewModel::BodyPicking::dropStaleLayer( const vector<SkinLayerValue>& listLayer )
    {
        if ( _placedLayer.has_value() == false )
            return;
        const bool bSameLayer = _placedLayer->_index < listLayer.size() && listLayer[_placedLayer->_index]._layer == _placedLayer->_layer;
        if ( bSameLayer == false )
            stop();
    }

    void CharacterPreviewViewModel::syncPreviewBody( Scene* pScene, bool bDeferApply )
    {
        GameObjectManager* pManager = Scene::findObjectManager( pScene );
        if ( pManager == nullptr )
            return;
        GameObject* pBody = pManager->resolveGameObject( _previewBody );
        if ( pBody == nullptr )
        {
            pBody = pManager->createGameObject( hashed_string( "PreviewCharacter" ) );
            if ( pBody == nullptr )
            {
                _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdPreviewBodyCreateFailed" ) );
                return;
            }
            // 애니메이터는 클립 폴더만 가진다(그래프 없이 클립 하나를 재생). 포즈는 같은 오브젝트의 유닛이 외형 조립으로 받은 스켈레톤으로 낸다.
            // 유닛(`SkeletalMeshComponent`)을 먼저 둔다 — 애니메이터는 시작할 때 같은 오브젝트의 유닛에 붙는다.
            const bool                 bUnitAndLook = pBody->addComponent<SkeletalMeshComponent>() != nullptr && pBody->addComponent<CharacterAppearanceComponent>() != nullptr;
            SkeletalAnimatorComponent* pAnimator    = bUnitAndLook ? pBody->addComponent<SkeletalAnimatorComponent>() : nullptr;
            const bool                 bComponents  = bUnitAndLook && pAnimator != nullptr;
            if ( bComponents == false )
            {
                pManager->destroyGameObject( pBody );
                _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdPreviewBodyComponentsFailed" ) );
                return;
            }
            pAnimator->setAnimationSetPath( string_view( _document.getPaths()._animationSet.c_str() ) );
            // 몸 동작(굽 · 지글 · 동공 · 체액)은 몸 프로필이 있는 외형에서만 일한다 — 없는 몸에서는 쉰다. 몸 탭의 미리보기 단추가 이것을 부른다.
            // 이름 칸은 팩 데이터(*.charactereditor.xml 의 wipeEvent)에서 온다 — 코드로 붙인 컴포넌트는 데이터 파일이 칸을 채우지 못한다.
            // 컴포넌트에 편집기 전용 setter 를 두지 않는다.
            CharacterBodyDynamicsComponent* pDynamics = pBody->addComponent<CharacterBodyDynamicsComponent>();
            if ( pDynamics != nullptr )
                kCharacterPreviewViewModelField<WipeEvent>.edit( *pDynamics ) = _document.getPack()._wipeEvent;
            _previewBody         = pBody->getHandle();
            _bPreviewBodyDressed = SW_FALSE;
        }
        CharacterAppearanceComponent* pAppearance = pBody->getComponent<CharacterAppearanceComponent>();
        const AppearanceEditModel&    appearance  = _document.getAppearanceModel();
        const AppearanceDatabase&     database    = _document.getDatabase();
        const bool                    bChanged    = _bPreviewBodyDressed == false || _previewBodyRevision != appearance.getRevision() || _previewDatabaseRevision != database.getRevision();
        // 슬라이더를 끄는 동안은 다시 입히지 않는다 — 피팅이 무거워 놓을 때 한 번 푼다(첫 입히기는 기다리지 않는다).
        const bool bDeferred = bDeferApply && _bPreviewBodyDressed;
        const bool bSkip     = pAppearance == nullptr || bChanged == false;
        if ( bSkip || bDeferred )
            return;
        // 기준 프리셋이 없는 선택은 팩 데이터의 미리보기 몸 위에 입힌다(`makePreviewSelection`).
        pAppearance->previewSelection( _document.makePreviewSelection(), database );
        _previewBodyRevision     = appearance.getRevision();
        _previewDatabaseRevision = database.getRevision();
        _bPreviewBodyDressed     = SW_TRUE;
    }

    void CharacterPreviewViewModel::gatherPreview( Scene* pScene )
    {
        State& state = _state;
        state._listSocketAxisLine.clear();
        state._listPenetrationLine.clear();
        state._listPickLine.clear();
        state._pickVertexCount = 0;

        GameObject*                         pBody       = resolvePreviewBody( pScene );
        const CharacterAppearanceComponent* pAppearance = pBody != nullptr ? pBody->getComponent<CharacterAppearanceComponent>() : nullptr;
        const SkeletalAnimatorComponent*    pAnimator   = pBody != nullptr ? pBody->getComponent<SkeletalAnimatorComponent>() : nullptr;
        const hashed_string&                clip        = _document.getSelectedClip();
        state._bHasBody                                 = pBody != nullptr;
        state._bHasAnimator                             = pAnimator != nullptr;
        state._bClipPlaying                             = pAnimator != nullptr && clip.empty() == false && pAnimator->getCurrentStateName() == clip && pAnimator->isAnimationActive();
        state._assembleCount                            = pAppearance != nullptr ? pAppearance->getAssembleCount() : 0u;
        if ( pBody == nullptr )
        {
            // 몸이 없으면 표면이 쥔 `Keep` 메시를 놓는다
            _picking.releaseSurfaces();
            return;
        }
        if ( _document.getPaths()._rigPath.empty() == false )
            syncRigPreview( *pBody );
        // 소켓 축과 기즈모 자리(`syncPreviewGizmo`)가 이 프레임의 같은 포즈를 쓴다.
        const SkeletalMeshComponent* pUnit = pBody->getComponent<SkeletalMeshComponent>();
        if ( pUnit != nullptr )
            _socketFrame->refreshPose( *pUnit );
        _picking.gatherOutline( pScene, *pBody, _bodyState, _bodySelectedSection, _state );
        if ( pAppearance != nullptr )
            gatherSocketAxes( *pBody );
        gatherPenetrationPoints( *pBody );
        // 미리보기 조립이 푼 피팅 결과를 확인 표시에 올린다(세대가 바뀔 때만).
        const bool bNewFit = pAppearance != nullptr && pAppearance->meshAssembly().getLastFitResult() != nullptr && kCharacterPreviewViewModelField<FitResultRevision>.read( pAppearance->meshAssembly() ) != _seenFitRevision;
        if ( bNewFit )
        {
            _document.setFitResult( *pAppearance->meshAssembly().getLastFitResult() );
            _seenFitRevision = kCharacterPreviewViewModelField<FitResultRevision>.read( pAppearance->meshAssembly() );
        }
    }

    void CharacterPreviewViewModel::syncPreviewGizmo( Scene* pScene, EditorSelectionSubsystem& selection )
    {
        GameObjectManager* pManager = Scene::findObjectManager( pScene );
        GameObject*        pBody    = pManager != nullptr ? pManager->resolveGameObject( _previewBody ) : nullptr;
        GameObject*        pProxy   = pManager != nullptr ? pManager->resolveGameObject( _gizmoProxy ) : nullptr;
        float4x4           desiredWorld{};
        float4x4           parentWorld{};
        const bool         bFrame = pBody != nullptr && tryGetSocketGizmoFrame( *pBody, desiredWorld, parentWorld );
        if ( bFrame == false )
        {
            if ( pProxy != nullptr )
                pManager->destroyGameObject( pProxy );
            _gizmoProxy   = GameObjectHandle{};
            _bGizmoPlaced = SW_FALSE;
            return;
        }
        if ( pProxy == nullptr )
        {
            pProxy = pManager->createGameObject( hashed_string( "GizmoProxy" ) );
            if ( pProxy == nullptr || pProxy->addComponent<SceneComponent>() == nullptr )
            {
                _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdGizmoTargetFailed" ) );
                return;
            }
            pProxy->setTransient( true ); // 대리의 변환은 되돌리기 단계가 아니다 — 끌기는 모델 편집 한 단계로만 남는다(`EditorTransaction::recordModify`)
            _gizmoProxy   = pProxy->getHandle();
            _bGizmoPlaced = SW_FALSE;
        }
        SceneComponent* pProxyScene = pProxy->getPrimarySceneComponent();
        if ( pProxyScene == nullptr )
            return;
        if ( selection.getPrimaryObject() != pProxy )
            selection.selectObject( pProxy );
        // 지난 그리기에 놓은 자리와 달라졌으면 기즈모가 옮긴 것이다 — 소켓 로컬 변환으로 되돌린다.
        bool           bMoved       = false;
        const float4x4 currentWorld = pProxyScene->getWorldMatrix();
        if ( _bGizmoPlaced )
        {
            for ( uint32 element = 0; element < CharacterPreviewViewModelInternal::kMatrixElementCount && bMoved == false; ++element )
            {
                bMoved = MathUtil::abs( currentWorld.data()[element] - _placedGizmoWorld.data()[element] ) > MathUtil::kLooseEpsilon;
            }
        }
        // 월드 두 행렬에 몸의 월드가 함께 곱혀 있어 나누면 유닛 공간과 같은 로컬이다 — 소켓 파일의 부모 기준 변환으로 쓴다. 끄는 동안의 편집은 모델이 한 구간으로 쥔다(`readEditInteraction`).
        if ( bMoved )
            _document.reportEdit( _document.getSocketModel().setUnitTransform( _document.getSelectedSocket(), currentWorld, parentWorld ) );
        if ( bMoved == false )
        {
            pProxyScene->setWorldTransform( desiredWorld );
            _placedGizmoWorld = pProxyScene->getWorldMatrix();
        }
        else
        {
            _placedGizmoWorld = currentWorld; // 다음 그리기는 모델 값으로 다시 놓는다(위 `bMoved == false` 경로가 desired 로 맞춘다)
        }
        _bGizmoPlaced = SW_TRUE;
    }

    bool CharacterPreviewViewModel::tryGetSocketGizmoFrame( const GameObject& body, float4x4& outWorld, float4x4& outParentWorld ) const
    {
        // 편집 중(저장 전) 소켓 정의를 몸의 지금 포즈에 얹는다 — 소켓 축(`gatherSocketAxes`)과 같은 뼈 배열이다(이 프레임의 `gatherPreview` 가 `_socketFrame` 에 옮겨 둔 것).
        // 부모 해석은 런타임의 것(`SocketSet::tryComputeParentTransform`)이다.
        const SkeletalMeshComponent* pUnit      = body.getComponent<SkeletalMeshComponent>();
        const SceneComponent*        pBodyScene = body.getPrimarySceneComponent();
        const SocketSet&             sockets    = _document.getSocketModel().getSockets();
        const SocketDef*             pSocket    = sockets.findSocket( _document.getSelectedSocket() );
        const bool                   bBodyReady = pUnit != nullptr && pBodyScene != nullptr;
        if ( bBodyReady == false || pSocket == nullptr )
            return false;
        float4x4 parentUnit{};
        if ( sockets.tryComputeParentTransform( *pSocket, _socketFrame->getPoseBones(), parentUnit ) == false )
            return false; // 모르는 부모 본 — 소켓 축이 상태 줄에 이유를 남긴다
        outParentWorld = parentUnit * pBodyScene->getWorldMatrix();
        outWorld       = pSocket->makeLocalTransform() * outParentWorld;
        return true;
    }

    void CharacterPreviewViewModel::syncRigPreview( GameObject& body )
    {
        PoseModifierComponent* pRig = body.getComponent<PoseModifierComponent>();
        if ( _bRigPreview == SW_FALSE )
        {
            if ( pRig != nullptr && pRig->isRigEnabled() )
                pRig->setRigEnabled( false );
            return;
        }
        if ( pRig == nullptr )
        {
            pRig = body.addComponent<PoseModifierComponent>();
            if ( pRig == nullptr )
            {
                _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdPreviewBodyRigFailed" ) );
                _bRigPreview = SW_FALSE;
                return;
            }
        }
        const string_view rigPath( _document.getPaths()._rigPath.c_str() );
        if ( string_view( pRig->getRigPath() ) != rigPath )
            pRig->setRigPath( rigPath );
        if ( pRig->isRigEnabled() == false )
            pRig->setRigEnabled( true );
    }

    void CharacterPreviewViewModel::gatherSocketAxes( const GameObject& body )
    {
        using Internal                          = CharacterPreviewViewModelInternal;
        const SkeletalMeshComponent* pUnit      = body.getComponent<SkeletalMeshComponent>();
        const SceneComponent*        pBodyScene = body.getPrimarySceneComponent();
        if ( pUnit == nullptr || pBodyScene == nullptr )
            return;
        // 편집 중(저장 전) 소켓 정의를 몸의 지금 포즈(`gatherPreview` 가 옮겼다)에 얹어 자리를 구한다 — 저장하지 않아도 끄는 대로 축이 따라온다. 표는 소켓 표 세대가 같으면 다시 풀지 않는다.
        const SocketEditModel& socketModel = _document.getSocketModel();
        const SocketSet&       sockets     = socketModel.getSockets();
        if ( _socketFrame->resolve( sockets, socketModel.getRevision() ) == false )
        {
            _document.setStatus( _socketFrame->getResolveError() ); // 모르는 부모 본 같은 편집 오류 — 축을 그리지 않고 알린다
            _socketResolveError = _socketFrame->getResolveError();
            return;
        }
        const ResolvedSocketTable& table     = _socketFrame->getTable();
        const CharacterBoneArray&  poseBones = _socketFrame->getPoseBones();
        // 프레임마다 다시 푸는 오류라 풀리면 지운다 — 몸이 외형을 입기 전(뼈 하나짜리 스켈레톤) 프레임의 오류가 상태 줄에 남아 있었다. 다른 일이 남긴 글은 건드리지 않는다.
        if ( _socketResolveError.empty() == false && _document.getStatus() == _socketResolveError )
            _document.setStatus( string_view{} );
        _socketResolveError.clear();
        const float4x4       bodyWorld      = pBodyScene->getWorldMatrix();
        const hashed_string& selectedSocket = _document.getSelectedSocket();
        for ( const SocketDef& socket : sockets.getSockets() )
        {
            const SocketID socketID = table.findSocket( socket._name );
            float4x4       unitTransform{};
            if ( socketID == kInvalidSocketID || table.tryComputeUnitTransform( socketID, poseBones, unitTransform ) == false )
                continue;
            const float4x4       world     = unitTransform * bodyWorld;
            const bool           bSelected = socket._name == selectedSocket;
            const float32        length    = bSelected ? Internal::kSelectedSocketAxisLength : Internal::kSocketAxisLength;
            const float3         origin    = world.getTranslation();
            const quaternion     rotation  = world.getRotationLossy();
            EditorVisualizerLine prototype{};
            prototype._color = float4{ 1.0f, 1.0f, 1.0f, bSelected ? 1.0f : Internal::kSocketAxisAlpha };
            EditorVisualizerGeometryUtil::appendAxes( _state._listSocketAxisLine, origin, rotation, length, prototype );
        }
    }

    void CharacterPreviewViewModel::gatherPenetrationPoints( const GameObject& body )
    {
        using Internal                                                   = CharacterPreviewViewModelInternal;
        const SceneComponent*                            pScene          = body.getPrimarySceneComponent();
        const CharacterEditorViewModel::FitCheckSummary& fit             = _document.getFit();
        const bool                                       bHasPenetration = _document.hasFit() && fit.hasPenetration();
        if ( bHasPenetration == false || pScene == nullptr )
            return;
        // 피팅은 바인드 공간에서 풀므로 몸 오브젝트의 월드 변환으로 옮긴다. 십자 표시 하나가 정점 하나다(앞쪽 일부만 들고 있다).
        const float4x4       world = pScene->getWorldMatrix();
        EditorVisualizerLine prototype{};
        prototype._color = Internal::kPenetrationColor;
        for ( const CharacterEditorViewModel::FitCheckSummary::PenetrationSummary& penetration : fit._listPenetration )
        {
            for ( const float3& point : penetration._listPoint )
            {
                EditorVisualizerGeometryUtil::appendCross( _state._listPenetrationLine, float3::transform( point, world ), Internal::kPenetrationMarkLength, prototype );
            }
        }
    }

    void CharacterPreviewViewModel::BodyPicking::gatherOutline( Scene* pScene, const GameObject& body, const BodyCustomizationViewState& bodyState, optional<uint32> selectedSection, State& outState )
    {
        using Internal = CharacterPreviewViewModelInternal;
        collectObjects( pScene, body );
        outState._pickVertexCount = Internal::countPickVertices( _listObject );
        EditorVisualizerLine highlight{};
        highlight._colorRole = EditorVisualizerColorRole::SelectionOutline;
        // 드라이브가 고른 구간 · 고른 구간을 윤곽으로 긋는다(지금 포즈 — 집기와 같다). CPU 스키닝은 표시한 구간이 있는 오브젝트의, 긋는 정점만 한다.
        size_t         usedCount = 0;
        vector<uint32> listCorner;
        vector<uint8>  listVertexMask;
        for ( const GameObject* pObject : _listObject )
        {
            const Mesh* pMesh = Internal::findPickMesh( *pObject );
            if ( pMesh == nullptr )
                continue;
            Internal::collectMarkedCorners( *pMesh, bodyState, selectedSection, listCorner );
            if ( listCorner.empty() )
                continue;
            listVertexMask.assign( pMesh->getVertexCount(), 0 );
            for ( const uint32 vertex : listCorner )
            {
                if ( vertex < listVertexMask.size() )
                    listVertexMask[vertex] = 1;
            }
            const BodySurfacePick* pSurface = Internal::appendPickSurface( *pObject, pMesh, listVertexMask, _listOutlineSurface, usedCount );
            if ( pSurface == nullptr )
                continue;
            for ( size_t first = 0; first + 2u < listCorner.size(); first += 3u )
            {
                for ( size_t edge = 0; edge < 3; ++edge )
                {
                    const uint32 from = listCorner[first + edge];
                    const uint32 to   = listCorner[first + ( edge + 1u ) % 3u];
                    if ( from >= pSurface->_listPosition.size() || to >= pSurface->_listPosition.size() )
                        continue;
                    EditorVisualizerLine line = highlight;
                    line._from                = pSurface->_listPosition[from];
                    line._to                  = pSurface->_listPosition[to];
                    outState._listPickLine.push_back( line );
                }
            }
        }
        _listOutlineSurface.resize( usedCount );
        if ( _marker.has_value() )
            EditorVisualizerGeometryUtil::appendCross( outState._listPickLine, *_marker, Internal::kPickMarkLength, highlight );
    }

    void CharacterPreviewViewModel::BodyPicking::collectObjects( Scene* pScene, const GameObject& body )
    {
        _listObject.clear();
        _listObject.push_back( &body ); // 몸이 첫 오브젝트다 — 피부 층 배치는 이것만 본다
        const CharacterAppearanceComponent* pAppearance = body.getComponent<CharacterAppearanceComponent>();
        const GameObjectManager*            pManager    = Scene::findObjectManager( pScene );
        if ( pAppearance == nullptr || pManager == nullptr )
            return;
        pAppearance->collectPartObjects( _listPart );
        for ( const GameObjectHandle& handle : _listPart )
        {
            const GameObject* pPart = pManager->resolveGameObject( handle );
            if ( pPart != nullptr )
                _listObject.push_back( pPart );
        }
    }

    bool CharacterPreviewViewModel::playPreviewClip( Scene* pScene, bool bLoop )
    {
        GameObject*                pBody     = resolvePreviewBody( pScene );
        SkeletalAnimatorComponent* pAnimator = pBody != nullptr ? pBody->getComponent<SkeletalAnimatorComponent>() : nullptr;
        const hashed_string&       clip      = _document.getSelectedClip();
        return pAnimator != nullptr && pAnimator->preloadClip( clip ) && pAnimator->crossfade( clip, bLoop ? LoopMode::Loop : LoopMode::Once, Duration::zero() );
    }

    void CharacterPreviewViewModel::stopPreviewClip( Scene* pScene )
    {
        GameObject*                pBody     = resolvePreviewBody( pScene );
        SkeletalAnimatorComponent* pAnimator = pBody != nullptr ? pBody->getComponent<SkeletalAnimatorComponent>() : nullptr;
        if ( pAnimator != nullptr )
            pAnimator->stop();
    }

    GameObject* CharacterPreviewViewModel::resolvePreviewBody( Scene* pScene ) const
    {
        GameObjectManager* pManager = Scene::findObjectManager( pScene );
        return pManager != nullptr ? pManager->resolveGameObject( _previewBody ) : nullptr;
    }

    void CharacterPreviewViewModel::postBodyPreview( Scene* pScene, const BodyCustomizationViewModel::PreviewCommand& command )
    {
        BodyCustomizationViewModel::applyPreview( resolvePreviewBody( pScene ), command );
    }

    void CharacterPreviewViewModel::gatherBodyTab( Scene* pScene )
    {
        using State = BodyCustomizationViewState;
        // 고른 구간 · 강조 드라이브는 줄 번호다. 옷을 바꾸거나 외형 데이터를 다시 읽으면 줄이 바뀌므로, 지난 상태에서 열쇠를 잡아 새 상태에서 다시 찾는다.
        const bool              bHadSection = _bodySelectedSection.has_value() && *_bodySelectedSection < _bodyState._listSection.size();
        const State::SectionRow sectionKey  = bHadSection ? _bodyState._listSection[*_bodySelectedSection] : State::SectionRow{};
        const bool              bHadDrive   = _bodyHighlightDrive < _bodyState._listDrive.size();
        const State::DriveRow   driveKey    = bHadDrive ? _bodyState._listDrive[_bodyHighlightDrive] : State::DriveRow{};
        BodyCustomizationViewModel::gather( _document.getAppearanceModel(), _document.getDatabase(), resolvePreviewBody( pScene ), _bodyHighlightDrive, _bodyState );
        _bodySelectedSection.reset();
        for ( uint32 row = 0; bHadSection && row < static_cast<uint32>( _bodyState._listSection.size() ); ++row )
        {
            const State::SectionRow& candidate   = _bodyState._listSection[row];
            const bool               bSameVisual = candidate._owner == sectionKey._owner && candidate._visual == sectionKey._visual;
            const bool               bSamePart   = candidate._part == sectionKey._part && candidate._section == sectionKey._section;
            if ( bSameVisual && bSamePart )
            {
                _bodySelectedSection = row;
                break;
            }
        }
        uint32 drive = constant::InvalidIndex::kUint32;
        for ( uint32 row = 0; bHadDrive && row < static_cast<uint32>( _bodyState._listDrive.size() ); ++row )
        {
            if ( _bodyState._listDrive[row]._parameter == driveKey._parameter && _bodyState._listDrive[row]._drive == driveKey._drive )
            {
                drive = row;
                break;
            }
        }
        if ( drive == _bodyHighlightDrive )
            return;
        // 드라이브 줄이 옮겨졌다(외형 데이터를 다시 읽었다). 강조는 모으기가 번호로 칠하므로 새 번호로 한 번 더 모은다.
        _bodyHighlightDrive = drive;
        BodyCustomizationViewModel::gather( _document.getAppearanceModel(), _document.getDatabase(), resolvePreviewBody( pScene ), _bodyHighlightDrive, _bodyState );
    }

    void CharacterPreviewViewModel::dropStalePickLayer()
    {
        _picking.dropStaleLayer( _document.getAppearanceModel().getSelection()._listSkinLayer );
    }

    const BodySurfacePick* CharacterPreviewViewModel::BodyPicking::pick( Scene* pScene, const GameObject& body, const Ray& ray, BodySurfaceHit& outHit )
    {
        using Internal = CharacterPreviewViewModelInternal;
        collectObjects( pScene, body );
        size_t usedCount = 0;
        for ( const GameObject* pObject : _listObject )
        {
            BodySurfacePick* pSurface = Internal::appendPickSurface( *pObject, Internal::findPickMesh( *pObject ), {}, _listSurface, usedCount );
            if ( pSurface != nullptr )
                pSurface->_bSkin = pObject == &body ? SW_TRUE : SW_FALSE; // 몸 메시가 없으면(조립 전) 첫 표면이 몸이 아니다
        }
        _listSurface.resize( usedCount );
        if ( _listSurface.empty() || _listSurface[0]._bSkin == SW_FALSE )
            return nullptr; // 몸 메시가 아직 없다(조립 전)
        // 층 배치는 피부(몸 표면)만 본다 — 옷 아래 피부에도 놓는다(층 UV 는 몸 UV 다). 구간 고르기는 부품까지 가장 가까운 것.
        const bool                                    bPlacingLayer = _placedLayer.has_value();
        const vector_reference<const BodySurfacePick> listCandidate = bPlacingLayer ? vector_reference<const BodySurfacePick>{ _listSurface.data(), 1 } : vector_reference<const BodySurfacePick>{ _listSurface };
        if ( BodySurfaceHit::pick( listCandidate, ray._origin, ray._direction, outHit ) == false )
            return nullptr;
        _marker    = outHit._position;
        _bDragging = bPlacingLayer ? SW_TRUE : SW_FALSE;
        ++_hitCount; // 층 배치 · 구간 고르기 모두 같은 집기다
        return &_listSurface[outHit._surface];
    }

    void CharacterPreviewViewModel::pickBodySurface( Scene* pScene, const Ray& ray )
    {
        const GameObject* pBody = resolvePreviewBody( pScene );
        if ( pBody == nullptr )
            return;
        BodySurfaceHit               hit{};
        const BodySurfacePick* const pSurface = _picking.pick( pScene, *pBody, ray, hit );
        if ( pSurface == nullptr )
            return;
        const optional<uint32> placedLayer = _picking.getPlacedLayer();
        if ( placedLayer.has_value() )
        {
            // 배치 — 끄는 동안 같은 층의 가운데를 맞은 UV 로 옮긴다(한 되돌리기 단계).
            (void)BodyCustomizationViewModel::placeSkinLayer( _document.getAppearanceModel(), *placedLayer, hit._uv );
            return;
        }
        if ( hit._section.has_value() && *hit._section < pSurface->_listSection.size() )
            _bodySelectedSection = BodyCustomizationViewModel::findSectionRow( _bodyState, pSurface->_listSection[*hit._section]._name );
    }

    void CharacterPreviewViewModel::saveThumbnail( const EditorPreviewViewport& viewport )
    {
        if ( _thumbnailCaptureTicket != 0 )
        {
            _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdThumbnailCaptureRunning" ) );
            return;
        }
        if ( _document.validateThumbnailTarget() == false )
            return; // 까닭은 상태 줄에 남았다
        const string                             presetName = _document.getPaths()._presetName;
        StringBuilder<constant::buffer::kMax128> requestName;
        requestName.appendFormat( "charactereditor.thumbnail.%#", presetName );
        const uint32 ticket = viewport.requestImagePNGBytes( requestName.view() );
        if ( ticket == 0 )
        {
            _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdThumbnailNeedsPreview" ) );
            return;
        }
        _thumbnailCaptureTicket = ticket;
        _thumbnailCapturePreset = presetName;
        SW_LOG_INFO_ID( "CharacterEditorPanel.CharacterEditorThumbnailPreset", "Character Editor: thumbnail of preset '%#' requested", _thumbnailCapturePreset.c_str() );
    }

    void CharacterPreviewViewModel::pollThumbnailCapture()
    {
        if ( _thumbnailCaptureTicket == 0 )
            return;
        // 제 표의 결과만 읽는다 — 같은 실행의 다른 요청(개발 명령 screenshot · 에디터 버튼)이 끝나도 이 요청의 끝으로 읽히지 않는다.
        if ( EditorPreviewViewport::findImageFileResult( _thumbnailCaptureTicket ) == ScreenshotTicketState::Pending )
            return;
        const uint32 ticket     = _thumbnailCaptureTicket;
        _thumbnailCaptureTicket = 0;
        vector<uint8> pngBytes;
        // 인코딩에 실패했거나 결과 기록 창을 벗어났으면(`Unknown`) 받지 못한다.
        if ( EditorPreviewViewport::takeImagePNGBytes( ticket, pngBytes ) == false )
        {
            _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdThumbnailCaptureFailed" ) );
            return;
        }
        _document.attachThumbnail( _thumbnailCapturePreset, std::move( pngBytes ) );
    }
} // namespace sw::editor
