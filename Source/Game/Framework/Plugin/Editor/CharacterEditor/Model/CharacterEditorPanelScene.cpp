// 캐릭터 편집 창의 문서 · 미리보기 씬 동기화(몸 · 기즈모 대리 · 제약 리그) · 썸네일과, 미리보기 탭의 값 모으기 · 명령(소켓 축 · 관통 점 · 몸 집기 윤곽 선,
// 애니메이션 재생, 몸 표면 집기)입니다(ImGui 없음). 그리기는 `CharacterEditorPanel.cpp`(View)이고 `PreviewViewState` 값만 본다(언리얼 컴포넌트 비주얼라이저가
// FPrimitiveDrawInterface 에 선 값을 넘기는 가름).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPreviewViewport.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Character/CharacterDataCache.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Character/Socket/ResolvedSocketTable.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/CharacterEditorPanel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodySurfacePick.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyDynamicsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    /** @class SocketPreviewFrame @brief 미리보기 몸의 포즈 뼈 배열과 풀어 둔 소켓 표를 쥡니다. 패널 하나가 하나 쥐고 프레임마다 쓴다.
     *  소켓 축(`gatherSocketAxes`)과 기즈모 자리(`findSocketGizmoFrame`)가 같은 포즈를 쓰고, 표는 소켓 표 세대와 뼈 이름 · 부모가 같으면 다시 풀지 않는다. */
    class SocketPreviewFrame
    {
    public:
        SocketPreviewFrame();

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
} // namespace sw::editor

namespace sw::editor
{
    namespace
    {
        struct CharacterEditorPanelSceneInternal
        {
            static constexpr EditorPanelSize kInitialSize        = EditorPanelSize::ofText( 101.0f, 47.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr float32         kPreviewFrameRadius = 1.4f;                                     ///< 미리보기 카메라가 담는 반지름(m) — 사람 키 하나

            static constexpr float32 kSocketAxisLength         = 0.08f; ///< 미리보기 소켓 축 길이(m)
            static constexpr float32 kSelectedSocketAxisLength = 0.18f; ///< 고른 소켓의 축 길이(m)
            static constexpr float32 kSocketAxisAlpha          = 0.6f;  ///< 고르지 않은 소켓 축의 알파
            static constexpr float32 kPenetrationMarkLength    = 0.01f; ///< 관통 점 십자의 한 팔 길이(m)
            static constexpr float32 kPickMarkLength           = 0.02f; ///< 집은 자리 십자의 한 팔 길이(m)
            static constexpr uint32  kHighlightTriangleBudget  = 4000;  ///< 강조 구간 윤곽으로 긋는 삼각형 상한(넘으면 고르게 건너뛴다 — 큰 몸에서 프레임을 지키려고)
            static constexpr float4  kPenetrationColor{ 1.0f, 0.2f, 0.2f, 1.0f };

            /** @brief 축 셋(X · Y · Z)과 그 테마 색 역할입니다. */
            static constexpr EditorVisualizerColorRole kArrAxisRole[] = { EditorVisualizerColorRole::AxisX, EditorVisualizerColorRole::AxisY, EditorVisualizerColorRole::AxisZ };

            /** @brief 열린 Character Editor 가 요청한 썸네일 캡처를 아직 거두지 않았으면 진행 중입니다(캡처 뒤 저장소 쓰기는 `LocalStoreRequests` 가 본다). */
            [[nodiscard]] static AutomationReadiness readThumbnailCapture()
            {
                const EditorPanelRegistrySubsystem* pManager = editor::findSubsystem<EditorPanelRegistrySubsystem>();
                const CharacterEditorPanel*         pPanel   = pManager != nullptr ? pManager->findPanel<CharacterEditorPanel>() : nullptr;
                if ( pPanel == nullptr )
                    return AutomationReadiness::notApplicable();
                return pPanel->isThumbnailCapturePending() ? AutomationReadiness::waiting( 0, "the Character Editor thumbnail capture is not collected yet" ) : AutomationReadiness::ready();
            }

            static float3 getAxis( uint32 axis ) { return float3{ axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f }; }

            /** @brief 가운데 @p center 에 팔 길이 @p arm 의 세 축 십자를 더합니다. */
            static void addCross( vector<EditorVisualizerLine>& outListLine, const float3& center, float32 arm, const EditorVisualizerLine& prototype )
            {
                for ( uint32 axis = 0; axis < 3; ++axis )
                {
                    EditorVisualizerLine line = prototype;
                    line._from                = center - getAxis( axis ) * arm;
                    line._to                  = center + getAxis( axis ) * arm;
                    outListLine.push_back( line );
                }
            }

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
                        surface._pKeptMesh = MeshCache::acquire( pMesh->getSourceAsset().str(), MeshCPUAccess::Keep );
                    pMesh = surface._pKeptMesh.get();
                }
                if ( pMesh == nullptr || pMesh->getVertexCount() == 0 )
                    return nullptr;
                const span<const float4x4>   listNoPalette{}; // 단단한 부품 — 스키닝하지 않는다
                const vector<float32>        listNoWeight{};  // 유닛이 없으면 모프 가중치가 없다
                const SkeletalMeshComponent* pUnit = object.getComponent<SkeletalMeshComponent>();
                surface.refresh( *pMesh, pUnit != nullptr ? pUnit->getMorphWeights() : listNoWeight, pUnit != nullptr ? pUnit->getSkinPalette() : listNoPalette, pScene->getWorldMatrix(),
                                 listVertexMask );
                ++inoutUsedCount;
                return &surface;
            }

            /** @brief 드라이브가 고른 구간 · 고른 구간의 삼각형 꼭짓점 번호(셋씩)를 모읍니다. 구간 · 인덱스는 CPU 정점을 놓은 메시에도 있다. */
            static void collectMarkedCorners( const Mesh& mesh, const BodyCustomizationViewState& state, const optional<uint32>& selectedRow, vector<uint32>& outListCorner )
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

    SW_EDITOR_PANEL( CharacterEditorPanel, CharacterEditorPanel::kPanelID, EditorPanelCategory::Custom, Extension );

    SW_AUTOMATION_BLOCKER( characterEditorThumbnail, "CharacterEditorThumbnail", &CharacterEditorPanelSceneInternal::readThumbnailCapture, Finish );

} // namespace sw::editor

namespace sw::editor
{
    SocketPreviewFrame::SocketPreviewFrame()
        : _bindBones{}
        , _poseBones{}
        , _table{}
        , _resolveError{}
        , _resolvedRevision{ 0 }
        , _bTableValid{ SW_FALSE }
        , _bResolved{ SW_FALSE }
    {
    }

    bool SocketPreviewFrame::isSameBones( const CharacterBoneArray& bones, const Skeleton& skeleton )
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

    void SocketPreviewFrame::refreshPose( const SkeletalMeshComponent& unit )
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

    bool SocketPreviewFrame::resolve( const SocketSet& sockets, uint32 revision )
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

    CharacterEditorPanel::CharacterEditorPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnOpen, CharacterEditorPanelSceneInternal::kInitialSize }
        , _document{ getAssetWriter(), getDocumentCommandStack(), SW_DELEGATE_LAMBDA( CharacterEditorViewModel::InteractionDelegate, [this]()
    { return readEditInteraction(); } ) } // 기반이 먼저 섰다. 문서의 쓰기 문과 스택이 있다(읽기 함수는 그리기 때만 부른다 — 기즈모 멤버는 그때 섰다)
        , _newName{}
        , _renameBuffer{}
        , _bClipLoop{ SW_TRUE }
        , _previewBody{}
        , _previewBodyRevision{ 0 }
        , _previewDatabaseRevision{ 0 }
        , _bPreviewBodyDressed{ SW_FALSE }
        , _bCustomizationOpen{ SW_TRUE }
        , _bCustomizationActive{ SW_FALSE }
        , _bGizmoPlaced{ SW_FALSE }
        , _bBodyPicking{ SW_FALSE }
        , _bBodyPickDrag{ SW_FALSE }
        , _bBodyPickShown{ SW_FALSE }
        , _seenFitRevision{ 0 }
        , _gizmo{}
        , _gizmoProxy{}
        , _placedGizmoWorld{}
        , _bRigPreview{ SW_FALSE }
        , _published{}
        , _previewState{}
        , _bodyState{}
        , _bodyHighlightDrive{ constant::invalid_index::kUint32 }
        , _bodySelectedSection{}
        , _bodyPickLayer{ constant::invalid_index::kUint32 }
        , _bodyPickLayerID{}
        , _bodyPickMarker{}
        , _bodyStepTimer{}
        , _pickObjectScratch{}
        , _pickPartScratch{}
        , _pickSurfaceScratch{}
        , _outlineSurfaceScratch{}
        , _socketFrame{ make_unique<SocketPreviewFrame>() }
        , _thumbnailCapturePreset{}
        , _thumbnailCaptureTicket{ 0 }
    {
    }

    CharacterEditorPanel::~CharacterEditorPanel() = default;

    bool CharacterEditorPanel::saveDocument( AssetWriter& writer )
    {
        return _document.saveFiles( writer ); // 실패 까닭은 상태 줄에 남는다
    }

    void CharacterEditorPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        vector<string> listAssetID;
        _document.collectFilesToSave( listAssetID );
        for ( const string& assetID : listAssetID )
        {
            appendFileToSave( assetID, outListPath );
        }
    }

    bool CharacterEditorPanel::hasUnsavedEditsOutsideStack() const
    {
        // 파일의 미저장은 파일마다의 저장 지점으로 본다(창 스택은 파일 여럿이 나눠 쓴다).
        return _document.isUnsaved() || EditorPreviewPanel::hasUnsavedEditsOutsideStack();
    }

    void CharacterEditorPanel::syncDocumentDirty()
    {
        if ( _document.isUnsaved() == false )
            clearDocumentDirty();
    }

    bool CharacterEditorPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, SocketSet::kAssetType );
    }

    string CharacterEditorPanel::getSaveAssetPath() const
    {
        return _document.isSocketsUnsaved() ? string{ _document.getPaths()._socketPath.c_str() } : string{ getLoadedAssetPath() };
    }

    void CharacterEditorPanel::onAssetMoved( string_view oldPath, string_view newPath )
    {
        _document.moveSocketFile( oldPath, newPath );
    }

    ToolAssetLoadResult CharacterEditorPanel::loadDocument( string_view path )
    {
        _document.ensureKindTable();           // 문서는 첫 그리기 전에 열릴 수 있다(시나리오 · 콘텐츠 브라우저) — 종류 표 없이 읽으면 모든 kind 가 모르는 종류다
        return _document.loadDocument( path ); // 읽으면 경로 칸도 @p path 로 맞는다. 못 읽으면 열린 표 · 칸 · 고름이 그대로다
    }

    string CharacterEditorPanel::getDefaultDocumentPath() const
    {
        return string{ _document.getPaths()._socketPath.c_str() }; // 처음 여는 문서는 팩 데이터가 채운 경로 칸의 소켓 파일이다
    }

    ScenePreviewPolicy CharacterEditorPanel::getPreviewPolicy() const
    {
        ScenePreviewPolicy policy = EditorPreviewPanel::getPreviewPolicy();
        policy._bPlay             = true; // 몸의 애니메이터 · 외형 조립은 게임과 같이 onBeginPlay 와 틱으로 돈다(언리얼 FPreviewScene)
        return policy;
    }

    void CharacterEditorPanel::populatePreviewScene( Scene& /*scene*/ )
    {
        // 몸은 외형 데이터를 읽은 뒤에 세운다(`syncPreviewBody`)
        _previewBody         = GameObjectHandle{};
        _bPreviewBodyDressed = SW_FALSE;
        _gizmoProxy          = GameObjectHandle{}; // 창을 닫았다 다시 열면 새 씬이다 — 앞 씬의 표시 오브젝트 핸들이 새 씬의 다른 오브젝트로 풀리지 않게
        _bGizmoPlaced        = SW_FALSE;
    }

    void CharacterEditorPanel::syncPreviewGizmo()
    {
        GameObjectManager* pManager = findPreviewManager();
        GameObject*        pBody    = pManager != nullptr ? pManager->resolveGameObject( _previewBody ) : nullptr;
        GameObject*        pProxy   = pManager != nullptr ? pManager->resolveGameObject( _gizmoProxy ) : nullptr;
        float4x4           desiredWorld{};
        float4x4           parentWorld{};
        const bool         bFrame = pBody != nullptr && findSocketGizmoFrame( *pBody, desiredWorld, parentWorld );
        if ( bFrame == false )
        {
            if ( pProxy != nullptr )
                pManager->destroyGameObject( pProxy );
            _gizmoProxy                   = GameObjectHandle{};
            _bGizmoPlaced                 = SW_FALSE;
            _published._socketGizmoPlaced = 0;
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
        SceneComponent* pScene = pProxy->getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        if ( getPreviewSelection().getPrimaryObject() != pProxy )
            getPreviewSelection().selectObject( pProxy );
        // 지난 그리기에 놓은 자리와 달라졌으면 기즈모가 옮긴 것이다 — 소켓 로컬 변환으로 되돌린다.
        bool           bMoved       = false;
        const float4x4 currentWorld = pScene->getWorldMatrix();
        if ( _bGizmoPlaced )
        {
            for ( uint32 element = 0; element < 16 && bMoved == false; ++element )
            {
                bMoved = MathUtil::abs( currentWorld.data()[element] - _placedGizmoWorld.data()[element] ) > MathUtil::kLooseEpsilon;
            }
        }
        // 월드 두 행렬에 몸의 월드가 함께 곱혀 있어 나누면 유닛 공간과 같은 로컬이다 — 소켓 파일의 부모 기준 변환으로 쓴다. 끄는 동안의 편집은 모델이 한 구간으로 쥔다(`readEditInteraction`).
        if ( bMoved )
            _document.reportEdit( _document.getSocketModel().setUnitTransform( _document.getSelectedSocket(), currentWorld, parentWorld ) );
        if ( bMoved == false )
        {
            pScene->setWorldTransform( desiredWorld );
            _placedGizmoWorld = pScene->getWorldMatrix();
        }
        else
        {
            _placedGizmoWorld = currentWorld; // 다음 그리기는 모델 값으로 다시 놓는다(위 `bMoved == false` 경로가 desired 로 맞춘다)
        }
        _bGizmoPlaced                 = SW_TRUE;
        _published._socketGizmoPlaced = 1;
    }

    bool CharacterEditorPanel::findSocketGizmoFrame( const GameObject& body, float4x4& outWorld, float4x4& outParentWorld ) const
    {
        // 편집 중(저장 전) 소켓 정의를 몸의 지금 포즈에 얹는다 — 소켓 축(`gatherSocketAxes`)과 같은 뼈 배열이다(이 프레임의 `gatherPreview` 가 `_socketFrame` 에 옮겨 둔 것).
        // 부모 해석은 런타임의 것(`SocketSet::computeParentTransform`)이다.
        const SkeletalMeshComponent* pUnit      = body.getComponent<SkeletalMeshComponent>();
        const SceneComponent*        pBodyScene = body.getPrimarySceneComponent();
        const SocketSet&             sockets    = _document.getSocketModel().getSockets();
        const SocketDef*             pSocket    = sockets.findSocket( _document.getSelectedSocket() );
        const bool                   bBodyReady = pUnit != nullptr && pBodyScene != nullptr;
        if ( bBodyReady == false || pSocket == nullptr )
            return false;
        float4x4 parentUnit{};
        if ( sockets.computeParentTransform( *pSocket, _socketFrame->getPoseBones(), parentUnit ) == false )
            return false; // 모르는 부모 본 — 소켓 축이 상태 줄에 이유를 남긴다
        outParentWorld = parentUnit * pBodyScene->getWorldMatrix();
        outWorld       = pSocket->makeLocalTransform() * outParentWorld;
        return true;
    }

    void CharacterEditorPanel::syncRigPreview( GameObject& body )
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

    void CharacterEditorPanel::syncPreviewBody()
    {
        GameObjectManager* pManager = findPreviewManager();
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
            // 인스펙터와 같은 길(PROPERTY 쓰기, onPropertyChanged)로 쓴다. 컴포넌트에 편집기 전용 setter 를 두지 않는다.
            CharacterBodyDynamicsComponent* pDynamics = pBody->addComponent<CharacterBodyDynamicsComponent>();
            if ( pDynamics != nullptr )
                CharacterBodyDynamicsComponent::StaticType()->requireCodeProperty( hashed_string( "_wipeEvent" ) ).setValue<hashed_string>( pDynamics, _document.getPreviewWipeEvent() );
            _previewBody         = pBody->getHandle();
            _bPreviewBodyDressed = SW_FALSE;
        }
        CharacterAppearanceComponent* pAppearance = pBody->getComponent<CharacterAppearanceComponent>();
        const AppearanceEditModel&    appearance  = _document.getAppearanceModel();
        const AppearanceDatabase&     database    = _document.getDatabase();
        const bool                    bChanged    = _bPreviewBodyDressed == false || _previewBodyRevision != appearance.getRevision() || _previewDatabaseRevision != database.getRevision();
        // 슬라이더를 끄는 동안은 다시 입히지 않는다 — 피팅이 무거워 놓을 때 한 번 푼다(첫 입히기는 기다리지 않는다).
        const bool bDeferred = _bCustomizationActive && _bPreviewBodyDressed;
        const bool bSkip     = pAppearance == nullptr || bChanged == false;
        if ( bSkip || bDeferred )
            return;
        // 기준 프리셋이 없는 선택은 팩 데이터의 미리보기 몸 위에 입힌다(`makePreviewSelection`).
        pAppearance->previewSelection( _document.makePreviewSelection(), database );
        _previewBodyRevision     = appearance.getRevision();
        _previewDatabaseRevision = database.getRevision();
        _bPreviewBodyDressed     = SW_TRUE;
    }

    GameObjectManager* CharacterEditorPanel::findPreviewManager() const
    {
        Scene* pScene = getPreviewScene();
        return Scene::findObjectManager( pScene );
    }

    void CharacterEditorPanel::revertDocument()
    {
        _document.revert();
    }

    void CharacterEditorPanel::collectPickObjects( const GameObject& body, vector<const GameObject*>& outListObject )
    {
        outListObject.clear();
        outListObject.push_back( &body ); // 몸이 첫 오브젝트다 — 피부 층 배치는 이것만 본다
        const CharacterAppearanceComponent* pAppearance = body.getComponent<CharacterAppearanceComponent>();
        const GameObjectManager*            pManager    = findPreviewManager();
        if ( pAppearance == nullptr || pManager == nullptr )
            return;
        pAppearance->collectPartObjects( _pickPartScratch );
        for ( const GameObjectHandle& handle : _pickPartScratch )
        {
            const GameObject* pPart = pManager->resolveGameObject( handle );
            if ( pPart != nullptr )
                outListObject.push_back( pPart );
        }
    }

    void CharacterEditorPanel::saveThumbnail()
    {
        if ( _thumbnailCaptureTicket != 0 )
        {
            _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdThumbnailCaptureRunning" ) );
            return;
        }
        if ( _document.validateThumbnailTarget() == false )
            return; // 까닭은 상태 줄에 남았다
        const string                             presetName = string{ _document.getPaths()._presetName.c_str() };
        StringBuilder<constant::buffer::kMax128> requestName;
        requestName.appendFormat( "charactereditor.thumbnail.%#", presetName );
        const uint32 ticket = getPreviewViewport().requestImagePNGBytes( requestName.view() );
        if ( ticket == 0 )
        {
            _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdThumbnailNeedsPreview" ) );
            return;
        }
        _thumbnailCaptureTicket = ticket;
        _thumbnailCapturePreset = presetName;
        SW_LOG_INFO_ID( "CharacterEditorPanel.CharacterEditorThumbnailPreset", "Character Editor: thumbnail of preset '%#' requested", _thumbnailCapturePreset.c_str() );
    }

    void CharacterEditorPanel::pollThumbnailCapture()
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

    bool CharacterEditorPanel::findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, 1.0f, 0.0f };
        outRadius = CharacterEditorPanelSceneInternal::kPreviewFrameRadius;
        return true;
    }

    GameObject* CharacterEditorPanel::resolvePreviewBody() const
    {
        GameObjectManager* pManager = findPreviewManager();
        return pManager != nullptr ? pManager->resolveGameObject( _previewBody ) : nullptr;
    }

    void CharacterEditorPanel::postBodyPreview( const BodyCustomizationViewModel::PreviewCommand& command )
    {
        BodyCustomizationViewModel::applyPreview( resolvePreviewBody(), command );
    }

    void CharacterEditorPanel::onPanelClosed()
    {
        // 닫힌 창은 모으기가 돌지 않는다 — 표면이 쥔 `Keep` 메시를 여기서 놓는다
        _pickSurfaceScratch.clear();
        _outlineSurfaceScratch.clear();
        EditorPreviewPanel::onPanelClosed();
    }

    void CharacterEditorPanel::gatherPreview()
    {
        PreviewViewState& state = _previewState;
        state._listSocketAxisLine.clear();
        state._listPenetrationLine.clear();
        state._listPickLine.clear();
        _published._previewPickVertexCount = 0;

        GameObject*                         pBody       = resolvePreviewBody();
        const CharacterAppearanceComponent* pAppearance = pBody != nullptr ? pBody->getComponent<CharacterAppearanceComponent>() : nullptr;
        const SkeletalAnimatorComponent*    pAnimator   = pBody != nullptr ? pBody->getComponent<SkeletalAnimatorComponent>() : nullptr;
        const hashed_string&                clip        = _document.getSelectedClip();
        state._bHasBody                                 = pBody != nullptr;
        state._bHasAnimator                             = pAnimator != nullptr;
        state._bClipPlaying                             = pAnimator != nullptr && clip.empty() == false && pAnimator->getCurrentStateName() == clip && pAnimator->isAnimationActive();
        state._assembleCount                            = pAppearance != nullptr ? pAppearance->getAssembleCount() : 0u;
        _published._previewAssembleCount                = state._assembleCount;
        _published._clipPlaying                         = state._bClipPlaying ? 1u : 0u;
        if ( pBody == nullptr )
        {
            // 몸이 없으면 표면이 쥔 `Keep` 메시를 놓는다
            _pickSurfaceScratch.clear();
            _outlineSurfaceScratch.clear();
            return;
        }
        if ( _document.getPaths()._rigPath.empty() == false )
            syncRigPreview( *pBody );
        // 소켓 축과 기즈모 자리(`syncPreviewGizmo`)가 이 프레임의 같은 포즈를 쓴다.
        const SkeletalMeshComponent* pUnit = pBody->getComponent<SkeletalMeshComponent>();
        if ( pUnit != nullptr )
            _socketFrame->refreshPose( *pUnit );
        gatherBodyPickOutline( *pBody );
        if ( pAppearance != nullptr )
            gatherSocketAxes( *pBody );
        gatherPenetrationPoints( *pBody );
        // 미리보기 조립이 푼 피팅 결과를 확인 표시에 올린다(세대가 바뀔 때만).
        const bool bNewFit = pAppearance != nullptr && pAppearance->getLastFitResult() != nullptr && pAppearance->getFitResultRevision() != _seenFitRevision;
        if ( bNewFit )
        {
            _document.setFitResult( *pAppearance->getLastFitResult() );
            _seenFitRevision = pAppearance->getFitResultRevision();
        }
    }

    bool CharacterEditorPanel::playPreviewClip()
    {
        GameObject*                pBody     = resolvePreviewBody();
        SkeletalAnimatorComponent* pAnimator = pBody != nullptr ? pBody->getComponent<SkeletalAnimatorComponent>() : nullptr;
        const hashed_string&       clip      = _document.getSelectedClip();
        return pAnimator != nullptr && pAnimator->preloadClip( clip ) && pAnimator->crossfade( clip, _bClipLoop == SW_TRUE ? LoopMode::Loop : LoopMode::Once, Duration::zero() );
    }

    void CharacterEditorPanel::stopPreviewClip()
    {
        GameObject*                pBody     = resolvePreviewBody();
        SkeletalAnimatorComponent* pAnimator = pBody != nullptr ? pBody->getComponent<SkeletalAnimatorComponent>() : nullptr;
        if ( pAnimator != nullptr )
            pAnimator->stop();
    }

    void CharacterEditorPanel::gatherBodyTab()
    {
        using State = BodyCustomizationViewState;
        // 고른 구간 · 강조 드라이브는 줄 번호다. 옷을 바꾸거나 외형 데이터를 다시 읽으면 줄이 바뀌므로, 지난 상태에서 열쇠를 잡아 새 상태에서 다시 찾는다.
        const bool              bHadSection = _bodySelectedSection.has_value() && *_bodySelectedSection < _bodyState._listSection.size();
        const State::SectionRow sectionKey  = bHadSection ? _bodyState._listSection[*_bodySelectedSection] : State::SectionRow{};
        const bool              bHadDrive   = _bodyHighlightDrive < _bodyState._listDrive.size();
        const State::DriveRow   driveKey    = bHadDrive ? _bodyState._listDrive[_bodyHighlightDrive] : State::DriveRow{};
        BodyCustomizationViewModel::gather( _document.getAppearanceModel(), _document.getDatabase(), resolvePreviewBody(), _bodyHighlightDrive, _bodyState );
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
        uint32 drive = constant::invalid_index::kUint32;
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
        BodyCustomizationViewModel::gather( _document.getAppearanceModel(), _document.getDatabase(), resolvePreviewBody(), _bodyHighlightDrive, _bodyState );
    }

    void CharacterEditorPanel::gatherSocketAxes( const GameObject& body )
    {
        using Internal                          = CharacterEditorPanelSceneInternal;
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
            if ( socketID == kInvalidSocketID || table.computeUnitTransform( socketID, poseBones, unitTransform ) == false )
                continue;
            const float4x4   world     = unitTransform * bodyWorld;
            const bool       bSelected = socket._name == selectedSocket;
            const float32    length    = bSelected ? Internal::kSelectedSocketAxisLength : Internal::kSocketAxisLength;
            const float3     origin    = world.getTranslation();
            const quaternion rotation  = world.getRotationLossy();
            for ( uint32 axis = 0; axis < 3; ++axis )
            {
                EditorVisualizerLine line{};
                line._from      = origin;
                line._to        = origin + float3::transform( Internal::getAxis( axis ), rotation ) * length;
                line._color     = float4{ 1.0f, 1.0f, 1.0f, bSelected ? 1.0f : Internal::kSocketAxisAlpha };
                line._colorRole = Internal::kArrAxisRole[axis];
                _previewState._listSocketAxisLine.push_back( line );
            }
        }
    }

    void CharacterEditorPanel::gatherPenetrationPoints( const GameObject& body )
    {
        using Internal                         = CharacterEditorPanelSceneInternal;
        const SceneComponent*  pScene          = body.getPrimarySceneComponent();
        const FitCheckSummary& fit             = _document.getFit();
        const bool             bHasPenetration = _document.hasFit() && fit.hasPenetration();
        if ( bHasPenetration == false || pScene == nullptr )
            return;
        // 피팅은 바인드 공간에서 풀므로 몸 오브젝트의 월드 변환으로 옮긴다. 십자 표시 하나가 정점 하나다(앞쪽 일부만 들고 있다).
        const float4x4       world = pScene->getWorldMatrix();
        EditorVisualizerLine prototype{};
        prototype._color = Internal::kPenetrationColor;
        for ( const FitPenetrationSummary& penetration : fit._listPenetration )
        {
            for ( const float3& point : penetration._listPoint )
            {
                Internal::addCross( _previewState._listPenetrationLine, float3::transform( point, world ), Internal::kPenetrationMarkLength, prototype );
            }
        }
    }

    void CharacterEditorPanel::gatherBodyPickOutline( const GameObject& body )
    {
        using Internal = CharacterEditorPanelSceneInternal;
        collectPickObjects( body, _pickObjectScratch );
        _published._previewPickVertexCount = Internal::countPickVertices( _pickObjectScratch );
        EditorVisualizerLine highlight{};
        highlight._colorRole = EditorVisualizerColorRole::SelectionOutline;
        // 드라이브가 고른 구간 · 고른 구간을 윤곽으로 긋는다(지금 포즈 — 집기와 같다). CPU 스키닝은 표시한 구간이 있는 오브젝트의, 긋는 정점만 한다.
        size_t         usedCount = 0;
        vector<uint32> listCorner;
        vector<uint8>  listVertexMask;
        for ( const GameObject* pObject : _pickObjectScratch )
        {
            const Mesh* pMesh = Internal::findPickMesh( *pObject );
            if ( pMesh == nullptr )
                continue;
            Internal::collectMarkedCorners( *pMesh, _bodyState, _bodySelectedSection, listCorner );
            if ( listCorner.empty() )
                continue;
            listVertexMask.assign( pMesh->getVertexCount(), 0 );
            for ( const uint32 vertex : listCorner )
            {
                if ( vertex < listVertexMask.size() )
                    listVertexMask[vertex] = 1;
            }
            const BodySurfacePick* pSurface = Internal::appendPickSurface( *pObject, pMesh, listVertexMask, _outlineSurfaceScratch, usedCount );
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
                    _previewState._listPickLine.push_back( line );
                }
            }
        }
        _outlineSurfaceScratch.resize( usedCount );
        if ( _bBodyPickShown == SW_TRUE )
            Internal::addCross( _previewState._listPickLine, _bodyPickMarker, Internal::kPickMarkLength, highlight );
    }

    void CharacterEditorPanel::dropStalePickLayer()
    {
        if ( _bodyPickLayer == constant::invalid_index::kUint32 )
            return;
        const vector<SkinLayerValue>& listLayer = _document.getAppearanceModel().getSelection()._listSkinLayer;
        if ( _bodyPickLayer < listLayer.size() && listLayer[_bodyPickLayer]._layer == _bodyPickLayerID )
            return;
        _bBodyPicking    = SW_FALSE;
        _bodyPickLayer   = constant::invalid_index::kUint32;
        _bodyPickLayerID = hashed_string{};
    }

    void CharacterEditorPanel::pickBodySurface( const Ray& ray )
    {
        using Internal          = CharacterEditorPanelSceneInternal;
        const GameObject* pBody = resolvePreviewBody();
        if ( pBody == nullptr )
            return;
        collectPickObjects( *pBody, _pickObjectScratch );
        vector<BodySurfacePick>& listSurface = _pickSurfaceScratch;
        size_t                   usedCount   = 0;
        for ( const GameObject* pObject : _pickObjectScratch )
        {
            BodySurfacePick* pSurface = Internal::appendPickSurface( *pObject, Internal::findPickMesh( *pObject ), {}, listSurface, usedCount );
            if ( pSurface != nullptr )
                pSurface->_bSkin = pObject == pBody ? SW_TRUE : SW_FALSE; // 몸 메시가 없으면(조립 전) 첫 표면이 몸이 아니다
        }
        listSurface.resize( usedCount );
        if ( listSurface.empty() || listSurface[0]._bSkin == SW_FALSE )
            return; // 몸 메시가 아직 없다(조립 전)
        // 층 배치는 피부(몸 표면)만 본다 — 옷 아래 피부에도 놓는다(층 UV 는 몸 UV 다). 구간 고르기는 부품까지 가장 가까운 것.
        const bool                                    bPlacingLayer = _bodyPickLayer != constant::invalid_index::kUint32;
        const vector_reference<const BodySurfacePick> listCandidate = bPlacingLayer ? vector_reference<const BodySurfacePick>{ listSurface.data(), 1 } : vector_reference<const BodySurfacePick>{ listSurface };
        BodySurfaceHit                                hit{};
        if ( BodySurfaceHit::pick( listCandidate, ray._origin, ray._direction, hit ) == false )
            return;
        _bodyPickMarker = hit._position;
        _bBodyPickShown = SW_TRUE;
        ++_published._bodyPickCount; // 층 배치 · 구간 고르기 모두 같은 집기다
        if ( bPlacingLayer )
        {
            // 배치 — 끄는 동안 같은 층의 가운데를 맞은 UV 로 옮긴다(한 되돌리기 단계).
            (void)BodyCustomizationViewModel::placeSkinLayer( _document.getAppearanceModel(), _bodyPickLayer, hit._uv );
            _bBodyPickDrag = SW_TRUE;
            return;
        }
        const BodySurfacePick& surface = listSurface[hit._surface];
        if ( hit._section.has_value() && *hit._section < surface._listSection.size() )
            _bodySelectedSection = BodyCustomizationViewModel::findSectionRow( _bodyState, surface._listSection[*hit._section]._name );
    }
} // namespace sw::editor
