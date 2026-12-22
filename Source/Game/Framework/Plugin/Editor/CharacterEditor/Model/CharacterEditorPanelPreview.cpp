// 캐릭터 편집 창 미리보기 탭의 값 모으기와 명령입니다(ImGui 없음) — 소켓 축 · 관통 점 · 몸 집기 윤곽 선, 애니메이션 재생, 몸 표면 집기.
// 그리기는 `CharacterEditorPanel.cpp`(View)이고 `PreviewViewState` 값만 본다(언리얼 컴포넌트 비주얼라이저가 FPrimitiveDrawInterface 에 선 값을 넘기는 가름).
#include "pch.h"

#include "Core/Math/MatrixMath.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/Character/Socket/ResolvedSocketTable.h"
#include "Engine/Character/Socket/SocketSet.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshCache.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/CharacterEditorPanel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodySurfacePick.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/SocketPreviewFrame.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"

namespace sw::editor
{
    namespace
    {
        struct CharacterEditorPanelPreviewInternal
        {
            static constexpr float32 kSocketAxisLength         = 0.08f; ///< 미리보기 소켓 축 길이(m)
            static constexpr float32 kSelectedSocketAxisLength = 0.18f; ///< 고른 소켓의 축 길이(m)
            static constexpr float32 kSocketAxisAlpha          = 0.6f;  ///< 고르지 않은 소켓 축의 알파
            static constexpr float32 kPenetrationMarkLength    = 0.01f; ///< 관통 점 십자의 한 팔 길이(m)
            static constexpr float32 kPickMarkLength           = 0.02f; ///< 집은 자리 십자의 한 팔 길이(m)
            static constexpr uint32  kHighlightTriangleBudget  = 4000;  ///< 강조 구간 윤곽으로 긋는 삼각형 상한(넘으면 고르게 건너뛴다 — 큰 몸에서 프레임을 지키려고)
            static constexpr float4  kPenetrationColor{ 1.0f, 0.2f, 0.2f, 1.0f };

            /** @brief 축 셋(X · Y · Z)과 그 테마 색 역할입니다. */
            static constexpr EditorVisualizerColorRole kArrAxisRole[] = { EditorVisualizerColorRole::AxisX, EditorVisualizerColorRole::AxisY, EditorVisualizerColorRole::AxisZ };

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
             * @brief 집기 오브젝트(첫 것이 몸)의 메시를 지금 포즈로 월드에 옮긴 표면을 짓습니다(`BodySurfacePick`). 스켈레탈 유닛이면 그 스킨 팔레트로 스키닝한다.
             * @details 몸 메시가 없으면(조립 전) 첫 표면이 몸이 아니다 — 쓰는 쪽이 `_bSkin` 을 본다.
             */
            static void buildPickSurfaces( const vector<const GameObject*>& listObject, vector<BodySurfacePick>& inoutListSurface )
            {
                // 앞 프레임의 표면 칸을 다시 쓴다(정점 목록 저장 공간을 비우지 않는다) — 끝에서 쓴 수만 남긴다
                size_t                 usedCount = 0;
                const vector<float4x4> listNoPalette{}; // 단단한 부품 — 스키닝하지 않는다
                const vector<float32>  listNoWeight{};  // 유닛이 없으면 모프 가중치가 없다
                for ( size_t index = 0; index < listObject.size(); ++index )
                {
                    const GameObject&            object = *listObject[index];
                    const Mesh*                  pMesh  = findPickMesh( object );
                    const SkeletalMeshComponent* pUnit  = object.getComponent<SkeletalMeshComponent>();
                    const SceneComponent*        pScene = object.getPrimarySceneComponent();
                    if ( pMesh == nullptr || pScene == nullptr )
                        continue;
                    if ( usedCount == inoutListSurface.size() )
                        inoutListSurface.emplace_back();
                    BodySurfacePick& surface = inoutListSurface[usedCount];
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
                        continue; // 칸은 쓰지 않은 채로 둔다 — 다음 부품이 이어 쓴다
                    surface.refresh( *pMesh, pUnit != nullptr ? pUnit->getMorphWeights() : listNoWeight, pUnit != nullptr ? pUnit->getSkinPalette() : listNoPalette, pScene->getWorldMatrix() );
                    surface._bSkin = index == 0 ? SW_TRUE : SW_FALSE;
                    ++usedCount;
                }
                inoutListSurface.resize( usedCount );
            }
        };
    } // namespace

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
        _pickSurfaceScratch.clear(); // 닫힌 창은 모으기가 돌지 않는다 — 표면이 쥔 `Keep` 메시를 여기서 놓는다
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
            _pickSurfaceScratch.clear(); // 몸이 없으면 표면이 쥔 `Keep` 메시를 놓는다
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
        using Internal                          = CharacterEditorPanelPreviewInternal;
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
        using Internal                         = CharacterEditorPanelPreviewInternal;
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
        using Internal                              = CharacterEditorPanelPreviewInternal;
        const vector<const GameObject*>& listObject = _pickObjectScratch;
        collectPickObjects( body, _pickObjectScratch );
        _published._previewPickVertexCount = Internal::countPickVertices( listObject );
        EditorVisualizerLine highlight{};
        highlight._colorRole = EditorVisualizerColorRole::SelectionOutline;
        // 드라이브가 고른 구간 · 고른 구간을 윤곽으로 긋는다(지금 포즈 — 집기와 같다). 표면 스키닝은 윤곽이 있을 때만 한다(CPU 스키닝이 공짜가 아니다).
        bool bOutline = _bodySelectedSection.has_value() && *_bodySelectedSection < _bodyState._listSection.size();
        for ( const BodyCustomizationViewState::SectionRow& row : _bodyState._listSection )
        {
            bOutline = bOutline || row._bHighlighted == SW_TRUE;
        }
        if ( bOutline )
            Internal::buildPickSurfaces( listObject, _pickSurfaceScratch );
        else
            _pickSurfaceScratch.clear(); // 윤곽이 없으면 앞 프레임 표면이 남아 그려지지 않게 비운다(저장 공간은 둔다)
        for ( const BodySurfacePick& surface : _pickSurfaceScratch )
        {
            for ( const MeshSection& section : surface._listSection )
            {
                const optional<uint32> row       = BodyCustomizationViewModel::findSectionRow( _bodyState, section._name );
                const bool             bRowKnown = row.has_value() && *row < _bodyState._listSection.size();
                const bool             bMarked   = bRowKnown && ( _bodyState._listSection[*row]._bHighlighted != SW_FALSE || _bodySelectedSection == *row );
                if ( bMarked == false )
                    continue;
                // 큰 메시는 삼각형을 고르게 건너뛴다.
                const uint32 triangleCount = section._indexCount / 3u;
                const uint32 stride        = triangleCount > Internal::kHighlightTriangleBudget ? triangleCount / Internal::kHighlightTriangleBudget + 1u : 1u;
                for ( uint32 triangle = 0; triangle < triangleCount; triangle += stride )
                {
                    const uint32 first = section._firstIndex + triangle * 3u;
                    if ( first + 2u >= surface._listIndex.size() )
                        break;
                    const float3 arrCorner[] = { surface._listPosition[surface._listIndex[first]], surface._listPosition[surface._listIndex[first + 1u]],
                                                 surface._listPosition[surface._listIndex[first + 2u]] };
                    for ( uint32 edge = 0; edge < 3; ++edge )
                    {
                        EditorVisualizerLine line = highlight;
                        line._from                = arrCorner[edge];
                        line._to                  = arrCorner[( edge + 1u ) % 3u];
                        _previewState._listPickLine.push_back( line );
                    }
                }
            }
        }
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
        using Internal          = CharacterEditorPanelPreviewInternal;
        const GameObject* pBody = resolvePreviewBody();
        if ( pBody == nullptr )
            return;
        collectPickObjects( *pBody, _pickObjectScratch );
        vector<BodySurfacePick>& listSurface = _pickSurfaceScratch;
        Internal::buildPickSurfaces( _pickObjectScratch, listSurface );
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
