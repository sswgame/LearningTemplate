// 캐릭터 편집 창의 그리기 · 입력과 문서 · 미리보기 씬 동기화 · 썸네일 · 감시 값입니다.
#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/CharacterEditorPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Panel/Model/EditorPreviewViewport.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerGeometryUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Character/CharacterDataCache.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/BodySurfacePick.h"
#include "Engine/World/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Character/Socket/ResolvedSocketTable.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyDynamicsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyProfileCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>
#include <algorithm>

namespace sw::editor
{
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
        struct CharacterEditorPanelInternal
        {
            static constexpr uint32 kMatrixElementCount = 16; ///< `float4x4` 의 칸 수(기즈모가 옮겼는지 칸마다 견준다)

            static constexpr float32  kDragSpeed            = 0.005f;
            static constexpr float32  kRotationDragSpeed    = 0.5f;
            static constexpr int32    kLayerUp              = 1;  ///< 피부 층 한 칸 위(목록 뒤가 위다)
            static constexpr int32    kLayerDown            = -1; ///< 피부 층 한 칸 아래
            static constexpr float32  kPathButtonsColumns   = 32.0f;
            static constexpr float32  kBoneTreeLines        = 10.0f;
            static constexpr float32  kPresetListLines      = 5.0f;
            static constexpr float32  kExplanationListLines = 7.0f;
            static constexpr EditorPx kPreviewHeight{ 260.0f };        ///< 미리보기 뷰포트 높이(96 DPI 픽셀)
            static constexpr EditorPx kCustomizationReserve{ 150.0f }; ///< 꾸미기 머리글이 펼쳐졌을 때 뷰포트 아래에 남기는 높이(머리글 + 슬라이더 몇 줄, 96 DPI 픽셀)
            static constexpr float32  kUVDragSpeed = 0.002f;           ///< 체액 경로 점을 끄는 빠르기(UV)

            /**
             * @brief 데이터 형식 @p TDef 의 칸 @p pProperty 가 받는 범위(`PROPERTY( Min · Max )`)입니다. 이 패널의 슬라이더 칸은 모두 양 끝을 적는다.
             * @details 파일을 읽는 쪽이 같은 범위로 거절하므로 에디터가 따로 정하지 않는다.
             */
            template <typename TDef>
            static PropertyGridNumericRange getDataRange( const utf8* pProperty )
            {
                const PropertyGridNumericRange range = PropertyGridLayout::getNumericRange( TDef::StaticType()->requireCodeProperty( hashed_string( pProperty ) ), ObjectAddress{ nullptr } );
                SW_ASSERT( range._bHasClampMin && range._bHasClampMax );
                return range;
            }

            /** @brief 데이터 속성 글의 수입니다. 읽지 못하면(빈 칸) 0 입니다 — 고치는 칸이 0 에서 시작한다. */
            static float32 readFloat( const string& text )
            {
                float32 value = 0.0f;
                (void)StringUtil::parseFloat( text, value );
                return value;
            }

            /** @brief 입력칸의 글을 이름으로 바꿉니다. 비어 있으면 빈 이름입니다. */
            static hashed_string makeName( const utf8* pText )
            {
                return pText[0] == '\0' ? hashed_string{} : hashed_string( string_view( pText ) );
            }

            /**
             * @brief 이름 고르기 콤보입니다. 바뀌었으면 true 이고 @p outName 에 고른 이름이 담깁니다. 첫 항목은 빈 이름입니다.
             * @param collectNames `void( vector<hashed_string>& )` — 콤보가 열린 프레임에만 부른다(닫힌 프레임마다 목록을 짓지 않는다. 람다는 이 성능 이득 때문이다)
             */
            template <typename TCollectNames>
            static bool drawNameCombo( const utf8* pLabel, const hashed_string& current, const TCollectNames& collectNames, hashed_string& outName,
                                       const utf8* pFirstNameMark = nullptr )
            {
                bool bChanged = false;
                if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( pLabel, current.empty() ? "(none)" : current.c_str() ) )
                {
                    vector<hashed_string> listName;
                    collectNames( listName );
                    if ( EditorWidgets::drawSelectable( { "(none)", current.empty() } ) )
                    {
                        outName  = hashed_string{};
                        bChanged = true;
                    }
                    bool bFirstName = true;
                    for ( const hashed_string& name : listName )
                    {
                        const bool bSelected = name == current;
                        if ( EditorWidgets::drawSelectable( { name.c_str(), bSelected } ) )
                        {
                            outName  = name;
                            bChanged = true;
                        }
                        if ( bFirstName && pFirstNameMark != nullptr )
                            EditorAutomationTags::record( pFirstNameMark ); // 자동화가 첫 이름을 누를 자리
                        bFirstName = false;
                    }
                }
                return bChanged;
            }

            /** @brief 미리보기 뷰포트의 오빗 거리입니다. 미리보기 시나리오가 휠 줌(`EditorWheel`)을 단언하는 데 쓴다. 패널이 없으면 false 입니다. */
            [[nodiscard]] static bool readPreviewOrbitDistance( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const CharacterEditorPanel* pPanel = EditorPanelWatch::findPanel<CharacterEditorPanel, false>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getPreviewViewport().getOrbitDistance() );
                return true;
            }

            static constexpr EditorPanelSize kInitialSize        = EditorPanelSize::ofText( 101.0f, 47.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr float32         kPreviewFrameRadius = 1.4f;                                     ///< 미리보기 카메라가 담는 반지름(m) — 사람 키 하나

            static constexpr float32 kSocketAxisLength         = 0.08f; ///< 미리보기 소켓 축 길이(m)
            static constexpr float32 kSelectedSocketAxisLength = 0.18f; ///< 고른 소켓의 축 길이(m)
            static constexpr float32 kSocketAxisAlpha          = 0.6f;  ///< 고르지 않은 소켓 축의 알파
            static constexpr float32 kPenetrationMarkLength    = 0.01f; ///< 관통 점 십자의 한 팔 길이(m)
            static constexpr float32 kPickMarkLength           = 0.02f; ///< 집은 자리 십자의 한 팔 길이(m)
            static constexpr uint32  kHighlightTriangleBudget  = 4000;  ///< 강조 구간 윤곽으로 긋는 삼각형 상한(넘으면 고르게 건너뛴다 — 큰 몸에서 프레임을 지키려고)
            static constexpr float4  kPenetrationColor{ 1.0f, 0.2f, 0.2f, 1.0f };

            /** @brief 열린 Character Editor 가 요청한 썸네일 캡처를 아직 거두지 않았으면 진행 중입니다(캡처 뒤 저장소 쓰기는 `LocalStoreRequests` 가 본다). */
            [[nodiscard]] static AutomationReadiness readThumbnailCapture()
            {
                const EditorPanelCollectionSubsystem* pManager = editor::findSubsystem<EditorPanelCollectionSubsystem>();
                const CharacterEditorPanel*           pPanel   = pManager != nullptr ? pManager->findPanel<CharacterEditorPanel>() : nullptr;
                if ( pPanel == nullptr )
                    return AutomationReadiness::notApplicable();
                return pPanel->isThumbnailCapturePending() ? AutomationReadiness::waiting( 0, "the Character Editor thumbnail capture is not collected yet" ) : AutomationReadiness::ready();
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
                const vector<float4x4>       listNoPalette{}; // 단단한 부품 — 스키닝하지 않는다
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

    EditInteraction CharacterEditorPanel::readEditInteraction() const
    {
        // 위젯 끌기 · 기즈모 끌기 · 몸 표면 층 끌기 가운데 하나라도 쥐고 있으면 편집이 한 구간이다
        const bool bHolding = EditorWidgets::getEditInteraction() == EditInteraction::Continuous || _gizmo.isDragging() || _bBodyPickDrag == SW_TRUE;
        return bHolding ? EditInteraction::Continuous : EditInteraction::Commit;
    }

    void CharacterEditorPanel::drawDocumentContent()
    {
        using PackDataState = CharacterEditorViewModel::PackDataState;
        _document.flushEdits(); // 지난 그리기에 놓은 끌기는 여기서 되돌리기 한 단계로 오른다
        _document.ensurePackData();
        if ( _document.getPaths()._rigPath.empty() )
            _bRigPreview = SW_FALSE; // 리그가 없는 게임으로 바뀌면 켜 둔 단추도 내린다
        beginPreviewFrame();
        updateFocusedDocument();
        pollThumbnailCapture();
        if ( _document.getPackDataState() == PackDataState::Ready )
            ensureDocumentLoaded(); // 팩 데이터가 경로 칸을 채운 뒤에 읽는다
        if ( _document.getPackDataState() == PackDataState::Missing )
        {
            fixed_string<constant::buffer::kMax512> hint;
            formatTruncated( hint, "This game has no character editor data (%#)", _document.getPackDataPath() );
            EditorWidgets::drawEmptyHint( hint.c_str() );
            return;
        }
        if ( _document.getPackDataState() == PackDataState::Invalid )
        {
            EditorWidgets::drawEmptyHint( _document.getPackDataMessage().c_str() );
            return;
        }
        _document.ensureKindTable();
        _document.pollExternalChange( getLoadedAssetPath() );
        drawFileRow();
        drawHistoryRow();
        if ( _document.getStatus().empty() == false )
            EditorThemeUtil::textWarning( _document.getStatus().c_str() );
        if ( _document.hasExternalChange() )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "A socket file was changed on disk while this window has unsaved edits." );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "ReloadFromDiskDiscardEdits" ) } ) && _document.reloadSocketFile( getLoadedAssetPath() ) == false )
                SW_LOG_WARNING_ID( "CharacterEditorPanel.CharacterEditorSocketFile", "Character Editor: the socket file '%#' could not be reloaded - the edits stay", getLoadedAssetPath().c_str() ); // 까닭은 상태 줄에 남았다
        }
        ImGui::Separator();

        WatchValues& published            = _published;
        published._boneCount              = _document.getSkeleton().getBoneCount();
        published._socketCount            = static_cast<uint32>( _document.getSocketModel().getSockets().getSockets().size() );
        published._statusSet              = _document.getStatus().empty() ? 0u : 1u;
        published._presetCount            = static_cast<uint32>( _document.getPresetStore().getPresets().size() );
        published._equippedSlotCount      = _document.countEquippedSlots();
        const SocketDef* pPublishedSocket = _document.getSocketModel().findSocket( _document.getSelectedSocket() );
        published._selectedSocketX        = pPublishedSocket != nullptr ? pPublishedSocket->_translation._x : 0.0f;

        if ( const ScopedEditorTab tabBar = EditorWidgets::beginTabBar( "##CharacterEditorTabs" ) )
        {
            // 표지는 탭이 열렸든 아니든 탭 머리에 남긴다(자동화가 탭 제목을 눌러 고른다)
            const auto drawTab = [this]( const utf8* pLabel, const utf8* pMark, void ( CharacterEditorPanel::*pDrawTab )() )
            {
                const ScopedEditorTab tab = EditorWidgets::beginTabItem( pLabel );
                EditorAutomationTags::record( pMark );
                if ( tab )
                    ( this->*pDrawTab )();
            };
            drawTab( SW_LOCKEY( "EdPlugin", "Sockets" ), "charactereditor.tab.sockets", &CharacterEditorPanel::drawSocketTab );
            drawTab( SW_LOCKEY( "EdPlugin", "Skeleton" ), "charactereditor.tab.skeleton", &CharacterEditorPanel::drawSkeletonTab );
            drawTab( SW_LOCKEY( "EdPlugin", "Appearance" ), "charactereditor.tab.appearance", &CharacterEditorPanel::drawAppearanceTab );
            drawTab( SW_LOCKEY( "EdPlugin", "BodyTab" ), "charactereditor.tab.body", &CharacterEditorPanel::drawBodyTab );
            // 미리보기는 탭 하나다 — 다른 탭의 줄을 밀지 않고, 가려진 탭은 그리지 않는다(뷰포트를 부른 프레임만 렌더한다).
            drawTab( SW_LOCKEY( "EdPlugin", "Preview" ), "charactereditor.tab.preview", &CharacterEditorPanel::drawPreviewTab );
        }
    }

    void CharacterEditorPanel::drawPreviewTab()
    {
        if ( _document.isDatabaseLoaded() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "LoadTheAppearanceDataAppearanceTabToDress" ) );
            return;
        }
        syncPreviewBody();
        gatherPreview();
        const PreviewViewState& preview = _previewState;
        if ( preview._bHasAnimator )
            drawAnimationControls();
        if ( _document.getPaths()._rigPath.empty() == false )
        {
            EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdPlugin", "PreviewConstraintRig" ) }, _bRigPreview );
            EditorAutomationTags::record( "charactereditor.rigPreview" );
        }
        const AppearanceSelection& selection = _document.getAppearanceModel().getSelection();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "WearingOnBasePreset", TextArgumentList().addText( "wearing", selection._listSlot.empty() ? "none" : "selection" ).addText( "basePresetID", selection._basePresetID.empty() ? _document.getPreviewPresetID().c_str() : selection._basePresetID.c_str() ).addInteger( "appearance", static_cast<int64>( preview._assembleCount ) ) ).c_str() );
        const float2  available = float2{ ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y };
        const float32 minHeight = CharacterEditorPanelInternal::kPreviewHeight.toScreen();
        // 뷰포트가 남은 높이를 모두 차지하면 슬라이더가 늘 접힌 아래로 밀려 스크롤 없이는 닿지 못한다 — 펼쳐졌을 때는 아래 몇 줄 자리를 남긴다.
        const float32 reserve        = _bCustomizationOpen ? CharacterEditorPanelInternal::kCustomizationReserve.toScreen() : 0.0f;
        const float32 viewportHeight = available._y - reserve;
        syncPreviewGizmo();
        drawPreviewViewport( float2{ available._x, viewportHeight > minHeight ? viewportHeight : minHeight }, _gizmo.hasMouse() );
        _gizmo.draw( *this );
        recordGizmoMark();
        EditorAutomationTags::record( "charactereditor.previewScene" );
        drawBodyPickOverlay();
        // 모은 선(소켓 축 · 관통 점)을 뷰포트 이미지 위에 긋는다. 관통 점 십자 하나는 선 셋이다.
        const EditorPreviewViewport& viewport = getPreviewViewport();
        const float2                 position = viewport.getImagePosition();
        const float2                 size     = viewport.getImageSize();
        _published._penetrationMarkCount      = 0;
        const bool bHasImage                  = size._x > 0.0f && size._y > 0.0f;
        if ( preview._bHasBody && bHasImage )
        {
            float4x4 viewProjection{};
            float3   eye{};
            viewport.computeViewProjection( size._x / size._y, viewProjection, eye );
            (void)EditorViewportVisualizer::drawLines( ImGui::GetWindowDrawList(), viewProjection, position, size, preview._listSocketAxisLine );
            _published._penetrationMarkCount = EditorViewportVisualizer::drawLines( ImGui::GetWindowDrawList(), viewProjection, position, size, preview._listPenetrationLine ) / 3u;
        }
        // 슬라이더는 뷰포트 아래에 둔다 — 모습이 바뀌는 것을 보며 끈다.
        const ScopedEditorTreeNode customizationHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdPlugin", "CustomizeReleaseASliderToRefit" ), EditorTreeNodeFlags::DefaultOpen } );
        _bCustomizationOpen                            = customizationHeader.isOpen();
        if ( _bCustomizationOpen )
            drawCustomizationSliders( selection );
        else
            _bCustomizationActive = SW_FALSE;
    }

    void CharacterEditorPanel::recordGizmoMark()
    {
        // 시나리오가 기즈모 가운데(화면 평면 이동 손잡이)를 끌 수 있게 표시 오브젝트의 화면 자리를 적는다.
        if ( EditorAutomationTags::isEnabled() == false || _bGizmoPlaced == SW_FALSE )
            return;
        const EditorPreviewViewport& viewport = getPreviewViewport();
        const float2                 position = viewport.getImagePosition();
        const float2                 size     = viewport.getImageSize();
        if ( size._x <= 0.0f || size._y <= 0.0f )
            return;
        float4x4 viewProjection{};
        float3   eye{};
        viewport.computeViewProjection( size._x / size._y, viewProjection, eye );
        ImVec2 screen{};
        if ( EditorViewportProjectionUtil::projectPoint( viewProjection, _placedGizmoWorld.getTranslation(), position, size, screen ) == false )
            return;
        const float32 half = ImGui::GetFontSize() * 0.25f;
        EditorAutomationTags::recordRect( "charactereditor.gizmoCenter", float2{ screen.x - half, screen.y - half }, float2{ screen.x + half, screen.y + half } );
    }

    void CharacterEditorPanel::drawAnimationControls()
    {
        const vector<hashed_string>& listClipName = _document.getClipNames();
        if ( listClipName.empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "NoAnimationClipsIn", TextArgumentList().addText( "clipFolder", _document.getPaths()._animationSet.c_str() ) ).c_str() );
            return;
        }
        const hashed_string selectedClip = _document.getSelectedClip();
        EditorChrome::setNextItemWidthColumns( 32.0f );
        if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( "##PreviewClip", selectedClip.empty() ? "(select a clip)" : selectedClip.c_str() ) )
        {
            bool bFirst = true;
            for ( const hashed_string& name : listClipName )
            {
                if ( EditorWidgets::drawSelectable( { name.c_str(), name == selectedClip } ) )
                    _document.selectClip( name );
                if ( bFirst )
                    EditorAutomationTags::record( "charactereditor.clip.first" ); // 자동화가 첫 클립을 누를 자리
                bFirst = false;
            }
        }
        EditorAutomationTags::record( "charactereditor.clip" );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( "Loop##PreviewClip" ) );
        EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Loop" ), "Loop##PreviewClip" ) }, _bClipLoop );
        const hashed_string& clip = _document.getSelectedClip();
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( clip.empty() );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Play" ), "Play##PreviewClip" ) } ) )
            {
                if ( playPreviewClip() )
                    _document.clearStatus();
                else
                    _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdClipPlayFailed" ) );
            }
            EditorAutomationTags::record( "charactereditor.playClip" );
        }
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Stop" ), "Stop##PreviewClip" ) } ) )
            stopPreviewClip();
    }

    void CharacterEditorPanel::drawFileRow()
    {
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        CharacterEditorPaths& paths = _document.getMutablePaths();
        (void)EditorWidgets::drawAssetPathField( "##SocketPath", paths._socketPath, "sockets file", SocketSet::kExtension, nullptr ); // 콘텐츠 브라우저에서 끌어 놓을 수 있다
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "Load" ) } ) )
        {
            // 연 문서면 다시 읽고, 다른 파일이면 포커스로 넘겨 문서 바꾸기 길(미저장 확인 · 열린 경로는 기반)로 연다.
            const string_view fieldPath( paths._socketPath.c_str() );
            if ( fieldPath == string_view( getLoadedAssetPath() ) )
                reloadDocument();
            else if ( canAcceptDocumentPath( fieldPath ) )
                CharacterEditorViewModel::focusSocketFile( fieldPath );
            else
                _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdNotASocketFile" ) );
        }
        EditorAutomationTags::record( "charactereditor.loadSockets" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( canSaveDocument() == false );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "charactereditor", nullptr );
        }
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "New" ) } ) )
            _document.clearSockets();
        if ( canSaveDocument() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(modified)" );
        }
    }

    void CharacterEditorPanel::drawHistoryRow()
    {
        // 창의 되돌리기 줄은 이것 하나다. 소켓 · 포즈 · 외형 · 몸 데이터 편집이 모두 창 스택에 올라 Ctrl+Z · History 창과 같은 차례로 되돌린다(언리얼 · Godot 에셋 편집기도 창 단위다).
        drawUndoRedoButtons( "charactereditor" );
    }

    void CharacterEditorPanel::drawSocketTab()
    {
        // 목록(왼쪽) · 고른 소켓의 상세(오른쪽) 두 칸이 남은 높이를 모두 쓴다 — 언리얼 스켈레톤 에디터의 소켓 트리 · 디테일 배치. 예전에는 7 줄 고정 목록 아래에 상세를 쌓아
        // 소켓이 많으면 목록이 잘리고 창 아래 반이 비었다(ui_audit 36).
        constexpr ImGuiTableFlags kSplitFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
        const ScopedEditorTable   table       = EditorWidgets::beginTable( "##SocketSplit", { EditorTableColumn::stretch( "##List", 0.35f ), EditorTableColumn::stretch( "##Detail", 0.65f ) },
                                                                           kSplitFlags, EditorSize{ EditorWidth::inherit(), EditorHeight::fill() } );
        if ( table.isOpen() == false )
            return;
        ImGui::TableNextColumn();
        drawSocketList();
        ImGui::TableNextColumn();
        const SocketDef* pSelected = _document.getSocketModel().findSocket( _document.getSelectedSocket() );
        if ( pSelected != nullptr )
        {
            const SocketDef selected = *pSelected; // 편집이 표를 바꾸므로 복사본으로 그린다
            drawSocketDetail( selected );
        }
        else
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorCharacterEditor", "SocketNoSelection" ) );
        }
        drawSocketIssues();
    }

    void CharacterEditorPanel::drawSocketIssues()
    {
        for ( const string& issue : _document.getSocketModel().pollIssues() )
        {
            EditorThemeUtil::textWarning( issue.c_str() );
        }
    }

    void CharacterEditorPanel::drawSocketList()
    {
        const utf8* const pAdd = SW_LOCKEY( "EditorCharacterEditor", "AddSocketButton" );
        EditorWidth::fillLeaving( EditorChrome::measureSmallButton( pAdd ) + ImGui::GetStyle().ItemSpacing.x ).applyToNextItem();
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##NewSocketName" ), SW_LOCKEY( "EditorCharacterEditor", "NewSocketHint" ), _newName );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, pAdd } ) )
            _document.addSocket( CharacterEditorPanelInternal::makeName( _newName.c_str() ) );

        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##SocketList", EditorSize::inherit(), ImGuiChildFlags_Borders ) )
        {
            bool bFirst = true;
            for ( const SocketDef& socket : _document.getSocketModel().getSockets().getSockets() )
            {
                const bool bSelected = socket._name == _document.getSelectedSocket();
                if ( EditorWidgets::drawSelectable( { socket._name.c_str(), bSelected } ) )
                {
                    _document.selectSocket( socket._name );
                    _renameBuffer = socket._name.c_str();
                }
                if ( bFirst )
                {
                    EditorAutomationTags::record( "charactereditor.socket.first" );
                    bFirst = false;
                }
            }
        }
    }

    void CharacterEditorPanel::drawSocketDetail( const SocketDef& socket )
    {
        const hashed_string name    = socket._name;
        SocketEditModel&    sockets = _document.getSocketModel();

        EditorChrome::setNextItemWidthColumns( 24.0f );
        EditorWidgets::inputText( SW_WIDGET_ID( "##Rename" ), _renameBuffer );
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "Rename" ) } ) )
            _document.renameSocket( name, CharacterEditorPanelInternal::makeName( _renameBuffer.c_str() ) );
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "Mirror" ) } ) )
            _document.mirrorSocket( name );
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
        {
            _document.removeSocket( name );
            return;
        }

        string parent{ socket._parent.c_str() }; // 뼈 이름이 곧 키라 길이 상한이 없는 글로 고친다
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Parent" ) );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Parent" ), parent, ImGuiInputTextFlags_EnterReturnsTrue ) )
            _document.reportEdit( sockets.setParent( name, CharacterEditorPanelInternal::makeName( parent.c_str() ) ) );

        hashed_string pickedKind;
        if ( CharacterEditorPanelInternal::drawNameCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Kind" ), "Kind" ), socket._kind, [&sockets]( vector<hashed_string>& outListName )
        { outListName = sockets.getKindTable().getKinds(); }, pickedKind ) )
            _document.reportEdit( sockets.setKind( name, pickedKind ) );

        float3 translation = socket._translation;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Translation" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Translation" ), &translation._x, CharacterEditorPanelInternal::kDragSpeed ) )
            _document.reportEdit( sockets.setTranslation( name, translation ) );

        float3 degrees = socket._rotation.getEulerAngles() * MathUtil::kRadianToDegree;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Rotation" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Rotation" ), &degrees._x, CharacterEditorPanelInternal::kRotationDragSpeed ) )
            _document.reportEdit( sockets.setRotationDegrees( name, degrees ) );

        float3 scale = socket._scale;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Scale" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Scale" ), &scale._x, CharacterEditorPanelInternal::kDragSpeed ) )
            _document.reportEdit( sockets.setScale( name, scale ) );

        SocketAnchor anchor = socket._anchor;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Anchor" ) );
        if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##Anchor" ), anchor ) )
            _document.reportEdit( sockets.setAnchor( name, anchor ) );

        string previewMesh{ socket._previewMesh };
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "PreviewMesh" ) );
        if ( EditorWidgets::drawAssetPathField( "##Previewmesh", previewMesh, nullptr, nullptr, nullptr, true )._bSubmitted ) // 콘텐츠 브라우저에서 끌어 놓을 수 있다
            _document.reportEdit( sockets.setPreviewMesh( name, previewMesh ) );
    }

    void CharacterEditorPanel::drawSkeletonTab()
    {
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        CharacterEditorPaths& paths = _document.getMutablePaths();
        (void)EditorWidgets::drawAssetPathField( "##SkeletonPath", paths._skeletonPath, "skeleton", nullptr, nullptr );
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "LoadSkeleton" ) } ) )
            _document.loadSkeleton();
        EditorAutomationTags::record( "charactereditor.loadSkeleton" );

        ImGui::Separator();
        if ( _document.getSkeleton().getBoneCount() == 0 )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "LoadASkeletonToSeeItsBones" ) );
            return;
        }
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##BoneTree", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( CharacterEditorPanelInternal::kBoneTreeLines ) }, ImGuiChildFlags_Borders ) )
        {
            // 부모가 늘 앞에 있으므로(`Skeleton`) 뒤에서부터 앞 형제로 이어 붙이면 형제가 스켈레톤 순서가 된다. 본마다 전체를 훑는 O(n²) 와 노드마다의 벡터 할당을 한 번 훑기로 줄인다.
            const Skeleton& skeleton  = _document.getSkeleton();
            const uint32    boneCount = skeleton.getBoneCount();
            _listBoneFirstChild.clear(); // 비운 뒤 늘리면 모든 칸이 새 값으로 채워진다(저장 공간은 그대로)
            _listBoneFirstChild.resize( boneCount, constant::invalid_index::kInt32 );
            _listBoneNextSibling.clear();
            _listBoneNextSibling.resize( boneCount, constant::invalid_index::kInt32 );
            int32 firstRoot = constant::invalid_index::kInt32;
            for ( uint32 index = boneCount; index-- > 0; )
            {
                const int32 parentIndex     = skeleton.getBone( index )._parentIndex;
                int32&      head            = parentIndex < 0 ? firstRoot : _listBoneFirstChild[static_cast<uint32>( parentIndex )];
                _listBoneNextSibling[index] = head;
                head                        = static_cast<int32>( index );
            }
            for ( int32 rootIndex = firstRoot; rootIndex >= 0; rootIndex = _listBoneNextSibling[static_cast<uint32>( rootIndex )] )
            {
                drawBoneNode( static_cast<uint32>( rootIndex ) );
            }
        }
    }

    void CharacterEditorPanel::drawBoneNode( uint32 boneIndex )
    {
        const hashed_string bone       = _document.getSkeleton().getBone( boneIndex )._name;
        const int32         firstChild = _listBoneFirstChild[boneIndex];

        EditorTreeNodeDesc desc{ EditorTreeNodeKind::Node, bone.c_str(), EditorTreeNodeFlags::OpenOnArrow | EditorTreeNodeFlags::DefaultOpen | EditorTreeNodeFlags::SpanAvailWidth, bone.c_str() };
        desc._bLeaf = firstChild < 0;
        const ScopedEditorID       idScope( static_cast<int32>( boneIndex ) );
        const ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( desc );
        if ( node.isOpen() )
        {
            for ( int32 childIndex = firstChild; childIndex >= 0; childIndex = _listBoneNextSibling[static_cast<uint32>( childIndex )] )
            {
                drawBoneNode( static_cast<uint32>( childIndex ) );
            }
        }
    }

    void CharacterEditorPanel::drawAppearanceTab()
    {
        drawAppearanceDataRow();
        // 데이터 프리셋 내보내기는 데이터 줄 바로 아래 — 씬이 쓰는 결과물이라 창을 열면 보이는 자리에 둔다.
        drawDataPresetRow();
        ImGui::Separator();
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SelectionBasePresetBodySlotsCustomizationValues" ) );
        AppearanceEditModel&      appearance = _document.getAppearanceModel();
        const AppearanceSelection selection  = appearance.getSelection();
        drawSelectionHeader( selection );
        ImGui::Separator();
        drawSlotRows( selection );
        ImGui::Separator();
        drawCustomizationRows( selection );

        ImGui::Separator();
        drawExplanation();
        drawFitCheck();
        drawPresetRow();
    }

    void CharacterEditorPanel::drawBodyTab()
    {
        // MVVM: 그리기마다 한 번 모으고(ViewModel), 상태만 읽어 그리며, 바꿀 때는 이름 붙은 명령을 부른다.
        AppearanceEditModel& appearance = _document.getAppearanceModel();
        gatherBodyTab();
        const BodyCustomizationViewState& state = _bodyState;
        _document.openBodyData( state._bodyShapes ); // 고친 파일은 다시 읽지 않는다
        _published._bodyDataDirty           = _document.isBodyDataUnsaved() ? 1u : 0u;
        _published._bodyDataSerializeMicros = _document.getBodyDataSerializeMicros();
        _published._bodyLayerCount          = static_cast<uint32>( state._listLayer.size() );
        _published._bodyHiddenSlotCount     = static_cast<uint32>( std::count_if( state._listSlot.begin(), state._listSlot.end(), []( const BodyCustomizationViewState::SlotRow& row )
        { return row._bHidden == SW_TRUE; } ) );
        if ( _document.isDatabaseLoaded() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "LoadTheItemsFileAndTheAppearanceFolder" ) );
            return;
        }

        // 슬롯 숨김 — 투구 숨기기처럼 장비는 그대로 두고 외형 · 몸 채널만 뺀다.
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "BodySlotVisibility" ) );
        for ( const BodyCustomizationViewState::SlotRow& row : state._listSlot )
        {
            bool                 bHidden = row._bHidden == SW_TRUE;
            const ScopedEditorID idScope( row._slot.c_str() );
            if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, "##hidden", &bHidden } ) )
                (void)appearance.setSlotHidden( row._slot, bHidden );
            if ( row._item.empty() == false )
                EditorAutomationTags::record( "charactereditor.body.slot.equipped" ); // 입은 칸의 숨김 — 자동화가 누를 자리(같은 프레임의 첫 것이 남는다)
            ImGui::SameLine();
            ImGui::TextUnformatted( row._slot.c_str() );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", row._item.empty() ? "-" : row._item.c_str() );
        }
        EditorAutomationTags::record( "charactereditor.body.slots" );
        ImGui::Separator();

        drawBodyDataRow();
        ImGui::Separator();
        drawBodyChannelRows( state );
        ImGui::Separator();
        drawBodySectionRows( state );
        ImGui::Separator();
        drawSkinLayerRows( state );
        ImGui::Separator();
        drawBodyDynamicsPreview( state );
        ImGui::Separator();
        drawBodyProfileRows( state );
    }

    void CharacterEditorPanel::drawBodyDataRow()
    {
        // 되돌리기는 창 위의 되돌리기 줄(`drawHistoryRow`)이 한다. 몸 데이터 세 파일의 편집도 창 스택에 고친 차례대로 오른다.
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.isBodyDataUnsaved() == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "BodyDataSave" ) } ) )
                (void)_document.saveBodyData( getAssetWriter() ); // 실패 까닭은 상태 줄에 남는다
        }
        EditorAutomationTags::record( "charactereditor.body.dataSave" );
        if ( _document.isBodyDataUnsaved() )
        {
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", SW_LOCKEY( "EdPlugin", "BodyDataUnsaved" ) );
        }
    }

    void CharacterEditorPanel::drawBodyChannelRows( const BodyCustomizationViewState& state )
    {
        using Internal            = CharacterEditorPanelInternal;
        BodyDataEditModel& shapes = _document.getBodyShapesModel();
        // 몸 채널 — 장비 · 프로필 · 슬라이더를 모은 값과 이 몸의 매핑(스켈레톤마다 *.bodyshape.xml). 매핑은 이 파일에서 고친다.
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "BodyChannels" ) );
        if ( state._listChannel.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "BodyChannelsEmpty" ) );
            return;
        }
        {
            const ScopedEditorTable table = EditorWidgets::beginTable( "##BodyChannels", 4, ImGuiTableFlags_SizingStretchProp );
            if ( table.isOpen() == false )
                return;
            for ( const BodyCustomizationViewState::ChannelRow& row : state._listChannel )
            {
                const ScopedEditorID idScope( row._channel.c_str() );
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( row._channel.c_str() );
                ImGui::TableNextColumn();
                ImGui::Text( "%.3f", row._value );
                ImGui::TableNextColumn();
                const utf8* pMapping = row._mapping == BodyChannelMapping::Mapped      ? SW_LOCKEY( "EdPlugin", "BodyChannelMapped" )
                                     : row._mapping == BodyChannelMapping::Unsupported ? SW_LOCKEY( "EdPlugin", "BodyChannelUnsupported" )
                                                                                       : SW_LOCKEY( "EdPlugin", "BodyChannelMissing" );
                if ( row._mapping == BodyChannelMapping::Missing )
                    ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", pMapping ); // 상태 색은 상태에만 — 매핑이 없으면 로드 오류다
                else
                    ImGui::TextDisabled( "%s", pMapping );
                ImGui::TableNextColumn();
                {
                    const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( shapes.isOpen() == false );
                    const BodyDataElementKey arrAxis[]     = {
                        BodyDataElementKey{ "Axis", "name", string( row._channel.c_str() ) }
                    };
                    if ( row._mapping == BodyChannelMapping::Missing )
                    {
                        if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "ChannelMap" ) } ) )
                            (void)BodyCustomizationViewModel::addAxis( shapes, row._channel );
                        ImGui::SameLine();
                        if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "ChannelUnsupported" ) } ) )
                            (void)BodyCustomizationViewModel::declareUnsupported( shapes, row._channel );
                    }
                    else if ( shapes.hasElement( arrAxis ) )
                    {
                        // 축 범위 — 슬라이더 값이 [min, max] 안에서 본 · 모프로 옮겨진다. 끄는 동안 한 되돌리기 단계.
                        float32 arrRange[2] = { Internal::readFloat( shapes.readAttribute( arrAxis, "min" ) ), Internal::readFloat( shapes.readAttribute( arrAxis, "max" ) ) };
                        if ( EditorWidgets::dragFloat2( SW_WIDGET_ID( "##range" ), arrRange, Internal::kDragSpeed ) )
                        {
                            (void)BodyCustomizationViewModel::setAxisValue( shapes, row._channel, "min", arrRange[0] );
                            (void)BodyCustomizationViewModel::setAxisValue( shapes, row._channel, "max", arrRange[1] );
                        }
                    }
                }
            }
        }
        EditorAutomationTags::record( "charactereditor.body.channels" );
    }

    void CharacterEditorPanel::drawBodySectionRows( const BodyCustomizationViewState& state )
    {
        BodyDataEditModel& visuals = _document.getVisualsModel();
        // 염색 구간 — 별칭 · 묶음 · 염색 여부와 해석이 건 염색 채널 수. 뷰포트에서 집으면 그 구간 줄을 고르고, 드라이브를 고르면 그 include · exclude 가 고르는 구간을 강조한다.
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "DyeSections" ) );
        if ( state._listSection.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "DyeSectionsEmpty" ) );
            return;
        }
        bool bPickingSections = _bBodyPicking == SW_TRUE && _bodyPickLayer == constant::invalid_index::kUint32;
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdPlugin", "PickSection" ), &bPickingSections } ) )
        {
            _bBodyPicking  = bPickingSections ? SW_TRUE : SW_FALSE;
            _bodyPickLayer = constant::invalid_index::kUint32;
        }
        EditorAutomationTags::record( "charactereditor.body.pickSection" );
        ImGui::SameLine();
        const utf8* pDriveLabel = _bodyHighlightDrive < state._listDrive.size() ? state._listDrive[_bodyHighlightDrive]._label.c_str() : SW_LOCKEY( "EdPlugin", "HighlightNone" );
        if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPlugin", "HighlightDrive" ), "HighlightDrive" ), pDriveLabel ) )
        {
            if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdPlugin", "HighlightNone" ), _bodyHighlightDrive >= state._listDrive.size() } ) )
                _bodyHighlightDrive = constant::invalid_index::kUint32;
            for ( uint32 drive = 0; drive < static_cast<uint32>( state._listDrive.size() ); ++drive )
            {
                if ( EditorWidgets::drawSelectable( { state._listDrive[drive]._label.c_str(), drive == _bodyHighlightDrive } ) )
                    _bodyHighlightDrive = drive;
                if ( drive == 0 )
                    EditorAutomationTags::record( "charactereditor.body.highlight.first" );
            }
        }
        EditorAutomationTags::record( "charactereditor.body.highlight" );
        const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##DyeSections",
                                                                         { { SW_LOCKEY( "EdPlugin", "ColumnSection" ) },
                                                                           { SW_LOCKEY( "EdPlugin", "ColumnAlias" ) },
                                                                           { SW_LOCKEY( "EdPlugin", "ColumnGroups" ) },
                                                                           { SW_LOCKEY( "EdPlugin", "ColumnDyeable" ) },
                                                                           { SW_LOCKEY( "EdPlugin", "ColumnDyeChannels" ) } },
                                                                         ImGuiTableFlags_SizingStretchProp );
        if ( table.isOpen() == false )
            return;
        for ( uint32 index = 0; index < static_cast<uint32>( state._listSection.size() ); ++index )
        {
            const BodyCustomizationViewState::SectionRow& row = state._listSection[index];
            const ScopedEditorID                          idScope( static_cast<int32>( index ) );
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            // 강조는 데이터 선택이다 — 강조색은 고른 줄 · 드라이브가 고른 구간에만(앱 화면 규칙).
            if ( EditorWidgets::drawSelectable( { row._section.c_str(), _bodySelectedSection == index || row._bHighlighted == SW_TRUE, EditorSelectableFlags::SpanAllColumns | EditorSelectableFlags::AllowOverlap } ) )
                _bodySelectedSection = index;
            ImGui::TableNextColumn();
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( visuals.isOpen() == false );
                string                   alias{ row._alias.c_str() };
                EditorWidth::fill().applyToNextItem();
                EditorWidgets::inputText( SW_WIDGET_ID( "##alias" ), alias );
                if ( ImGui::IsItemDeactivatedAfterEdit() )
                    (void)BodyCustomizationViewModel::setSectionAlias( visuals, row, alias.c_str() );
                ImGui::TableNextColumn();
                string groups{ row._groups.c_str() };
                EditorWidth::fill().applyToNextItem();
                EditorWidgets::inputText( SW_WIDGET_ID( "##groups" ), groups );
                if ( ImGui::IsItemDeactivatedAfterEdit() )
                    (void)BodyCustomizationViewModel::setSectionGroups( visuals, row, StringUtil::replace( groups.c_str(), " ", "" ) );
                ImGui::TableNextColumn();
                bool bDyeable = row._bDyeable == SW_TRUE;
                if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, "##dyeable", &bDyeable } ) )
                    (void)BodyCustomizationViewModel::setSectionDyeable( visuals, row, bDyeable );
            }
            ImGui::TableNextColumn();
            ImGui::Text( "%u", row._dyeCount );
        }
    }

    void CharacterEditorPanel::drawBodyProfileRows( const BodyCustomizationViewState& state )
    {
        using Internal              = CharacterEditorPanelInternal;
        BodyDataEditModel& profiles = _document.getBodyProfilesModel();
        if ( state._bodyProfile.empty() )
            return;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( profiles.isOpen() == false );
            // 지글 — 리그의 Jiggle 노드 묶음마다 물성. 파생 프로필에서 고치면 그 프로필에 덮어쓰기 원소가 생긴다(상속 표가 group 으로 합친다).
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "JiggleGroups" ) );
            for ( const BodyCustomizationViewState::JiggleRow& row : state._listJiggle )
            {
                const RigJiggleGroupParams& params = row._params;
                const ScopedEditorID        idScope( params._group.c_str() );
                ImGui::TextUnformatted( params._group.c_str() );
                struct JiggleField
                {
                    const utf8* _pAttribute;
                    const utf8* _pProperty;
                    float32     _value;
                };
                const JiggleField arrField[] = {
                    {      "stiffness",    "_stiffness",          params._stiffness},
                    {        "damping",      "_damping",            params._damping},
                    {   "gravityScale", "_gravityScale",       params._gravityScale},
                    {"maxSwingDegrees",     "_maxSwing", params._maxSwing.degrees()},
                    {   "impulseScale", "_impulseScale",       params._impulseScale}
                };
                for ( const JiggleField& field : arrField )
                {
                    const PropertyGridNumericRange range = Internal::getDataRange<RigJiggleGroupParams>( field._pProperty );
                    float32                        value = field._value;
                    bool                           bChanged{};
                    {
                        const ScopedEditorID idScope2( field._pAttribute );
                        EditorWidgets::drawPropertyRowLabel( field._pAttribute ); // 이름은 데이터 칸 이름이다(파일과 같은 철자)
                        bChanged = EditorWidgets::sliderFloat( SW_WIDGET_ID( "##value" ), &value, static_cast<float32>( range._clampMin ), static_cast<float32>( range._clampMax ) );
                    }
                    if ( bChanged )
                        (void)BodyCustomizationViewModel::setJiggleValue( profiles, state._bodyProfile, params._group, field._pAttribute, value );
                }
            }
            EditorAutomationTags::record( "charactereditor.body.jiggle" );
            ImGui::Separator();

            // 주름 — 표정이 주름 마스크 채널을 얼마나 켜는지.
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "Wrinkles" ) );
            const PropertyGridNumericRange intensityRange = Internal::getDataRange<CharacterBodyProfileDef>( "_wrinkleIntensity" );
            const PropertyGridNumericRange maskRange      = Internal::getDataRange<WrinkleRegionDef>( "_mask" );
            const PropertyGridNumericRange weightRange    = Internal::getDataRange<WrinkleSourceDef>( "_weight" );
            float32                        intensity      = state._wrinkleIntensity;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "WrinkleIntensity" ) );
            if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##wrinkleIntensity" ), &intensity, static_cast<float32>( intensityRange._clampMin ), static_cast<float32>( intensityRange._clampMax ) ) )
                (void)BodyCustomizationViewModel::setWrinkleIntensity( profiles, state._bodyProfile, intensity );
            for ( const BodyCustomizationViewState::WrinkleRow& row : state._listWrinkle )
            {
                const WrinkleRegionDef& region = row._region;
                const ScopedEditorID    idScope( region._region.c_str() );
                ImGui::TextUnformatted( region._region.c_str() );
                ImGui::SameLine();
                int32 mask = static_cast<int32>( region._mask );
                EditorWidgets::drawInlineLabel( "mask" ); // 데이터 칸 이름
                if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##mask" ), &mask, static_cast<int32>( maskRange._clampMin ), static_cast<int32>( maskRange._clampMax ) ) )
                    (void)BodyCustomizationViewModel::setWrinkleMask( profiles, state._bodyProfile, region._region, static_cast<uint32>( mask ) );
                for ( const WrinkleSourceDef& source : region._listSource )
                {
                    float32 weight = source._weight;
                    bool    bWeightChanged{};
                    {
                        const ScopedEditorID idScope2( source._expression.c_str() );
                        EditorWidgets::drawPropertyRowLabel( source._expression.c_str() ); // 표정 이름은 데이터 이름이다
                        bWeightChanged = EditorWidgets::sliderFloat( SW_WIDGET_ID( "##weight" ), &weight, static_cast<float32>( weightRange._clampMin ), static_cast<float32>( weightRange._clampMax ) );
                    }
                    if ( bWeightChanged )
                        (void)BodyCustomizationViewModel::setWrinkleWeight( profiles, state._bodyProfile, region._region, source._expression, weight );
                }
            }
            ImGui::Separator();

            // 체액 경로 — 얼굴 UV 위 흐름 길(점 둘 이상)과 흐름 값.
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "FluidPaths" ) );
            for ( const BodyCustomizationViewState::FluidRow& row : state._listFluid )
            {
                const ScopedEditorID idScope( row._name.c_str() );
                ImGui::TextUnformatted( row._name.c_str() );
                vector<float2> listPoint = row._listPathPoint;
                bool           bChanged  = false;
                for ( size_t point = 0; point < listPoint.size(); ++point )
                {
                    const ScopedEditorID idScope2( static_cast<int32>( point ) );
                    bChanged = EditorWidgets::dragFloat2( SW_WIDGET_ID( "##point" ), &listPoint[point]._x, Internal::kUVDragSpeed, 0.0f, 1.0f ) || bChanged;
                }
                if ( bChanged )
                    (void)BodyCustomizationViewModel::setFluidPath( profiles, state._bodyProfile, row._name, listPoint );
                if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "FluidAddPoint" ) } ) && listPoint.empty() == false )
                {
                    listPoint.push_back( listPoint.back() );
                    (void)BodyCustomizationViewModel::setFluidPath( profiles, state._bodyProfile, row._name, listPoint );
                }
                ImGui::SameLine();
                {
                    const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( listPoint.size() <= 2 );
                    if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "FluidRemovePoint" ) } ) )
                    {
                        listPoint.pop_back();
                        (void)BodyCustomizationViewModel::setFluidPath( profiles, state._bodyProfile, row._name, listPoint );
                    }
                }
                struct FluidField
                {
                    const utf8* _pAttribute;
                    const utf8* _pProperty;
                    float32     _value;
                    float32     _speed;
                };
                const FluidField arrField[] = {
                    {"ratePerSecond", "_ratePerSecond", row._ratePerSecond,   Internal::kDragSpeed},
                    {        "speed",         "_speed",         row._speed, Internal::kUVDragSpeed},
                    {       "radius",        "_radius",        row._radius, Internal::kUVDragSpeed}
                };
                for ( const FluidField& field : arrField )
                {
                    const PropertyGridNumericRange range = Internal::getDataRange<BodyFluidDef>( field._pProperty );
                    float32                        value = field._value;
                    bool                           bValueChanged{};
                    {
                        const ScopedEditorID idScope2( field._pAttribute );
                        EditorWidgets::drawPropertyRowLabel( field._pAttribute ); // 데이터 칸 이름
                        bValueChanged = EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), &value, field._speed, static_cast<float32>( range._clampMin ), static_cast<float32>( range._clampMax ) );
                    }
                    if ( bValueChanged )
                        (void)BodyCustomizationViewModel::setFluidValue( profiles, state._bodyProfile, row._name, field._pAttribute, value );
                }
            }
            EditorAutomationTags::record( "charactereditor.body.fluids" );
        }
    }

    void CharacterEditorPanel::drawBodyPickOverlay()
    {
        const EditorPreviewViewport& viewport = getPreviewViewport();
        const float2                 position = viewport.getImagePosition();
        const float2                 size     = viewport.getImageSize();
        const bool                   bNoImage = size._x <= 0.0f || size._y <= 0.0f;
        if ( bNoImage || _previewState._bHasBody == false )
            return;
        float4x4 viewProjection{};
        float3   eye{};
        viewport.computeViewProjection( size._x / size._y, viewProjection, eye );
        (void)EditorViewportVisualizer::drawLines( ImGui::GetWindowDrawList(), viewProjection, position, size, _previewState._listPickLine );
        dropStalePickLayer();
        if ( _bBodyPicking == SW_FALSE )
            return;
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "PickActiveHint" ) );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "PickCancel" ) } ) || EditorInputGUI::wasCancelPressed() )
        {
            _bBodyPicking = SW_FALSE;
            return;
        }
        const EditorPointerState pointer       = EditorInputGUI::getPointerState();
        const float2&            mouse         = pointer._position;
        const bool               bInsideImage  = mouse._x >= position._x && mouse._y >= position._y && mouse._x < position._x + size._x && mouse._y < position._y + size._y;
        const bool               bDown         = pointer.isDown( EditorMouseButton::Left );
        const bool               bPress        = bInsideImage && bDown && _gizmo.hasMouse() == false;
        const bool               bPlacingLayer = _bodyPickLayer != constant::invalid_index::kUint32;
        // 구간 고르기는 누른 프레임 한 번, 층 배치는 누른 동안 계속 따라간다.
        const bool bPickFrame = bPlacingLayer || pointer.wasPressed( EditorMouseButton::Left );
        if ( bPress == false || bPickFrame == false )
        {
            if ( _bBodyPickDrag == SW_TRUE && bDown == false )
                _bBodyPickDrag = SW_FALSE; // 끌기가 끝났다. 다음 그리기의 `flushEdits` 가 한 단계로 올린다
            return;
        }
        Ray ray{};
        if ( EditorViewportProjectionUtil::makeMouseRay( viewProjection.inverse(), position, size, ray ) )
            pickBodySurface( ray );
    }

    void CharacterEditorPanel::drawSkinLayerRows( const BodyCustomizationViewState& state )
    {
        const AppearanceDatabase& database   = _document.getDatabase();
        AppearanceEditModel&      appearance = _document.getAppearanceModel();
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SkinLayers" ) );
        if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPlugin", "AddSkinLayer" ), "AddSkinLayer" ), "" ) )
        {
            bool bPlaceableMarked = false;
            for ( size_t index = 0; index < state._listAvailableLayer.size(); ++index )
            {
                const hashed_string& layer = state._listAvailableLayer[index];
                if ( EditorWidgets::drawSelectable( { layer.c_str() } ) )
                    (void)BodyCustomizationViewModel::addSkinLayer( appearance, database, layer );
                if ( index == 0 )
                    EditorAutomationTags::record( "charactereditor.body.addLayer.first" );
                const SkinLayerDef* pDef       = database.getSkinLayers().findLayer( layer );
                const bool          bPlaceable = pDef != nullptr && pDef->_bPlaceable;
                if ( bPlaceableMarked == false && bPlaceable )
                {
                    EditorAutomationTags::record( "charactereditor.body.addLayer.placeable" ); // 배치 집기를 켤 수 있는 첫 층(문신 · 흉터)
                    bPlaceableMarked = true;
                }
            }
        }
        EditorAutomationTags::record( "charactereditor.body.addLayer" );
        if ( state._listLayer.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "SkinLayersEmpty" ) );
            return;
        }
        dropStalePickLayer();
        // 목록 뒤가 위다 — 위층부터 그려 위가 위에 보이게 한다.
        for ( size_t reverse = state._listLayer.size(); reverse > 0; --reverse )
        {
            const uint32                                index = static_cast<uint32>( reverse - 1 );
            const BodyCustomizationViewState::LayerRow& row   = state._listLayer[index];
            SkinLayerValue                              value = row._value;
            const ScopedEditorID                        idScope( static_cast<int32>( index ) );
            bool                                        bVisible = value._bHidden == SW_FALSE;
            if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, "##visible", &bVisible } ) )
            {
                value._bHidden = bVisible ? SW_FALSE : SW_TRUE;
                (void)appearance.setSkinLayer( index, value );
            }
            ImGui::SameLine();
            ImGui::TextUnformatted( value._layer.c_str() );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", row._category.c_str() );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "MoveUp" ) } ) )
                (void)appearance.moveSkinLayer( index, CharacterEditorPanelInternal::kLayerUp );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "MoveDown" ) } ) )
                (void)appearance.moveSkinLayer( index, CharacterEditorPanelInternal::kLayerDown );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "RemoveSkinLayer" ) } ) )
                (void)appearance.removeSkinLayer( index );

            // 색 — 견본 묶음이 있으면 견본 단추만(염색과 같은 팔레트), 없으면 자유 색.
            if ( row._listSwatch.empty() )
            {
                if ( EditorWidgets::colorEdit4( SW_WIDGET_ID( "##color" ), &value._color._r, ImGuiColorEditFlags_NoInputs ) )
                    (void)appearance.setSkinLayer( index, value );
            }
            for ( size_t swatch = 0; swatch < row._listSwatch.size(); ++swatch )
            {
                const float4& color = row._listSwatch[swatch];
                {
                    const ScopedEditorID idScope2( static_cast<int32>( swatch ) );
                    if ( ImGui::ColorButton( "##swatch", ImVec4( color._x, color._y, color._z, color._w ) ) )
                    {
                        value._color = SRGBColor{ color._x, color._y, color._z, color._w };
                        (void)appearance.setSkinLayer( index, value );
                    }
                }
                ImGui::SameLine();
            }
            ImGui::NewLine();
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "LayerOpacity" ), SW_LOCKEY( "EdPlugin", "LayerOpacityTooltip" ) );
            if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##opacity" ), &value._opacity, 0.0f, 1.0f ) )
                (void)appearance.setSkinLayer( index, value );
            if ( row._bPlaceable == SW_TRUE )
            {
                // 표면 집기 배치 — 켜고 미리보기 탭에서 몸을 누르고 끈다(맞은 UV 가 층 가운데가 된다).
                const bool bPlacing = _bBodyPicking == SW_TRUE && _bodyPickLayer == index;
                if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdPlugin", "PickPlaceLayer" ), bPlacing, EditorSelectableFlags::None, EditorWidth::measured( ImGui::CalcTextSize( SW_LOCKEY( "EdPlugin", "PickPlaceLayer" ) ).x ) } ) )
                {
                    _bBodyPicking    = bPlacing ? SW_FALSE : SW_TRUE;
                    _bodyPickLayer   = bPlacing ? constant::invalid_index::kUint32 : index;
                    _bodyPickLayerID = bPlacing ? hashed_string{} : value._layer;
                }
                if ( index == 0 || reverse == state._listLayer.size() )
                    EditorAutomationTags::record( "charactereditor.body.placeLayer" );
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "LayerOffset" ), SW_LOCKEY( "EdPlugin", "LayerOffsetTooltip" ) );
                bool bChanged = EditorWidgets::dragFloat2( SW_WIDGET_ID( "##offset" ), &value._offset._x, CharacterEditorPanelInternal::kDragSpeed, 0.0f, 1.0f );
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "LayerScale" ), SW_LOCKEY( "EdPlugin", "LayerScaleTooltip" ) );
                bChanged = EditorWidgets::dragFloat2( SW_WIDGET_ID( "##scale" ), &value._scale._x, CharacterEditorPanelInternal::kDragSpeed, SkinLayerValue::kMinScale, SkinLayerValue::kMaxScale ) || bChanged;
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "LayerRotation" ), SW_LOCKEY( "EdPlugin", "LayerRotationTooltip" ) );
                float32 rotationDegrees = value._rotation.degrees();
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##rotation" ), &rotationDegrees, CharacterEditorPanelInternal::kRotationDragSpeed, -SkinLayerValue::kMaxRotation, SkinLayerValue::kMaxRotation ) )
                {
                    value._rotation = Radians::fromDegrees( rotationDegrees );
                    bChanged        = true;
                }
                bool bMirror = value._bMirror == SW_TRUE;
                if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdPlugin", "LayerMirror" ), &bMirror } ) )
                {
                    value._bMirror = bMirror ? SW_TRUE : SW_FALSE;
                    bChanged       = true;
                }
                if ( bChanged )
                    (void)appearance.setSkinLayer( index, value );
            }
        }
    }

    void CharacterEditorPanel::drawBodyDynamicsPreview( const BodyCustomizationViewState& state )
    {
        using PreviewAction = BodyCustomizationViewModel::PreviewAction;
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "BodyDynamics" ) );
        if ( state._bHasBody == SW_FALSE || state._bodyProfile.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "BodyDynamicsNoProfile" ) );
            return;
        }
        // 미리보기 단추는 몸만 바꾼다(기록 없음) — 맞음은 지글, 울기 · 침은 체액 방아쇠, 지우기는 화장 번짐.
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "PreviewHit" ) } ) )
            postBodyPreview( { PreviewAction::Hit, {}, SW_FALSE } );
        EditorAutomationTags::record( "charactereditor.body.hit" );
        for ( const hashed_string& trigger : state._listFluidTrigger )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonKind::Text, trigger.c_str() } ) ) // 단추 이름은 데이터의 방아쇠 이름(Cry · Drool)이다
                postBodyPreview( { PreviewAction::Fluid, trigger, SW_FALSE } );
        }
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "ClearSmears" ) } ) )
            postBodyPreview( { PreviewAction::ClearSmears, {}, SW_FALSE } );
        // 동작 태그 시험(달리기 · 공격) — 몸에 태그를 켜 지글 동작 배율을 걸고, 켠 동안 걸음 간격마다 착지 충격을 준다.
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "ActionTagTest" ) );
        bool bAnyActive = false;
        for ( const BodyCustomizationViewState::ActionRow& action : state._listAction )
        {
            bool bActive = action._bActive == SW_TRUE;
            ImGui::SameLine();
            bool bToggled{};
            {
                const ScopedEditorID idScope( action._tag.c_str() );
                EditorWidgets::drawInlineLabel( action._tag.c_str() ); // 태그 이름은 데이터 이름이다
                bToggled = EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, "##tag", &bActive } );
            }
            if ( bToggled )
                postBodyPreview( { PreviewAction::ActionTag, action._tag, static_cast<uint8>( bActive ? SW_TRUE : SW_FALSE ) } );
            bAnyActive = bAnyActive || bActive;
        }
        EditorAutomationTags::record( "charactereditor.body.actionTest" );
        if ( _bodyStepTimer.updateRepeat( RealSeconds{ ImGui::GetIO().DeltaTime }, BodyCustomizationViewModel::kPreviewStepSeconds, bAnyActive ) )
            postBodyPreview( { PreviewAction::Step, {}, SW_FALSE } );
        if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##BodyDynamicsValues", 2, ImGuiTableFlags_SizingStretchProp ) )
        {
            const auto drawValue = []( const utf8* pLabel, float32 value )
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( pLabel );
                ImGui::TableNextColumn();
                ImGui::Text( "%.3f", value );
            };
            drawValue( SW_LOCKEY( "EdPlugin", "FootLift" ), state._footLift );
            drawValue( SW_LOCKEY( "EdPlugin", "PupilSize" ), state._pupilSize );
            drawValue( SW_LOCKEY( "EdPlugin", "EyeLight" ), state._eyeLuminance );
            drawValue( SW_LOCKEY( "EdPlugin", "JiggleDisplacement" ), state._jiggleDisplacement );
            drawValue( SW_LOCKEY( "EdPlugin", "FluidWetness" ), state._fluidWetness );
            drawValue( SW_LOCKEY( "EdPlugin", "SmearDilution" ), state._smearDilution );
        }
    }

    void CharacterEditorPanel::drawAppearanceDataRow()
    {
        const AppearanceDatabase& database = _document.getDatabase();
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        CharacterEditorPaths& paths = _document.getMutablePaths();
        (void)EditorWidgets::drawAssetPathField( "##ItemsPath", paths._itemsPath, "appearance items", nullptr, nullptr );
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        EditorWidgets::inputText( SW_WIDGET_ID( "##AppearanceFolder" ), paths._appearanceFolder );
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "LoadData" ) } ) )
            _document.loadAppearanceData();
        EditorAutomationTags::record( "charactereditor.loadData" );
        if ( _document.isDatabaseLoaded() )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "SlotsSetsPresets", TextArgumentList().addInteger( "slotsCount", static_cast<int64>( database.getSlotCatalog().getSlots().size() ) ).addInteger( "setsCount", static_cast<int64>( database.getSets().getSets().size() ) ).addInteger( "presetsCount", static_cast<int64>( database.getPresets().getPresets().size() ) ) ).c_str() );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "LoadTheItemsFileAndTheAppearanceFolder" ) );
    }

    void CharacterEditorPanel::drawSelectionHeader( const AppearanceSelection& selection )
    {
        const AppearanceDatabase& database   = _document.getDatabase();
        AppearanceEditModel&      appearance = _document.getAppearanceModel();
        string                    text; // 칸의 글이 곧 id 라 길이 상한이 없는 글로 고친다
        if ( _document.isDatabaseLoaded() )
        {
            hashed_string pickedPreset;
            const bool    bPresetPicked = CharacterEditorPanelInternal::drawNameCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "BasePreset" ), "Base preset" ), selection._basePresetID,
                                                                                       [&database]( vector<hashed_string>& outListName )
            {
                for ( const CharacterAppearanceDef& preset : database.getPresets().getPresets() )
                {
                    outListName.push_back( preset._id );
                }
            },
                                                                                    pickedPreset, "charactereditor.basePreset.first" );
            EditorAutomationTags::record( "charactereditor.basePreset" );
            if ( bPresetPicked )
                (void)appearance.setBasePreset( pickedPreset ); // 같은 값이면 false 이고 그대로 둔다
        }
        else
        {
            text = selection._basePresetID.c_str();
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "BasePreset" ) );
            if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Basepreset" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
                (void)appearance.setBasePreset( CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
        }
        text = selection._bodyType.c_str();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "BodyType" ) );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Bodytype" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
            (void)appearance.setBodyType( CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
        text = selection._bodyShape.c_str();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "BodyShape" ) );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Bodyshape" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
            (void)appearance.setBodyShape( CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
        text = selection._face.c_str();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Face" ) );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Face" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
            (void)appearance.setFace( CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
    }

    void CharacterEditorPanel::drawSlotRows( const AppearanceSelection& selection )
    {
        const AppearanceDatabase& database   = _document.getDatabase();
        AppearanceEditModel&      appearance = _document.getAppearanceModel();
        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "Slots" ) );
        if ( _document.isDatabaseLoaded() == false )
        {
            string text; // 칸의 글이 곧 아이템 id 라 길이 상한이 없는 글로 고친다
            for ( const AppearanceSlotRequest& request : selection._listSlot )
            {
                const ScopedEditorID idScope( request._slot.c_str() );
                text = request._itemID.c_str();
                EditorWidgets::drawPropertyRowLabel( request._slot.c_str() ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
                if ( EditorWidgets::inputText( SW_WIDGET_ID( "##item" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
                    (void)appearance.setSlotItem( request._slot, CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
            }
            EditorWidgets::inputText( SW_WIDGET_ID( "##NewSlot" ), _newName );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "AddSlot" ) } ) )
                (void)appearance.setSlotItem( CharacterEditorPanelInternal::makeName( _newName.c_str() ), hashed_string{} ); // 이미 있으면 false 이고 그대로 둔다
            return;
        }

        // 세트 고르기는 칸 목록 위에 둔다 — 패널이 낮아도 보이게.
        hashed_string pickedSet;
        const bool    bSetPicked = CharacterEditorPanelInternal::drawNameCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "EquipmentSet" ), "Equip set" ), hashed_string{},
                                                                                [&database]( vector<hashed_string>& outListName )
        {
            for ( const EquipmentSetDef& set : database.getSets().getSets() )
            {
                outListName.push_back( set._id );
            }
        },
                                                                             pickedSet, "charactereditor.equipSet.first" );
        EditorAutomationTags::record( "charactereditor.equipSet" );
        if ( bSetPicked && pickedSet.empty() == false )
            (void)appearance.equipSet( database, pickedSet ); // 이미 입고 있으면 false 이고 그대로 둔다

        // 데이터가 있으면 슬롯 표의 칸마다 그 칸에 낄 수 있는 아이템만 고르게 한다.
        bool bFirstSlot = true;
        for ( const AppearanceSlotDef& def : database.getSlotCatalog().getSlots() )
        {
            hashed_string        picked;
            const ScopedEditorID idScope( def._name.c_str() );
            if ( CharacterEditorPanelInternal::drawNameCombo( def._name.c_str(), appearance.findSlotItem( def._name ),
                                                              [&database, &def]( vector<hashed_string>& outListName )
            { AppearanceEditModel::collectSlotItems( database, def._name, outListName ); }, picked ) )
                (void)appearance.setSlotItem( def._name, picked );
            if ( bFirstSlot )
            {
                EditorAutomationTags::record( "charactereditor.slot.first" );
                bFirstSlot = false;
            }
            // 비움(빈 아이템)과 달리 요청 자체를 빼서 기본 프리셋의 것이 다시 보이게 한다. 요청이 있는 칸에만 버튼을 둔다.
            if ( VectorUtil::findBy<&AppearanceSlotRequest::_slot>( selection._listSlot, def._name ) != nullptr &&
                 EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                (void)appearance.removeSlot( def._name );
        }
    }

    void CharacterEditorPanel::drawCustomizationRows( const AppearanceSelection& selection )
    {
        AppearanceEditModel& appearance = _document.getAppearanceModel();
        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "CustomizationValues" ) );
        for ( const CustomizationValue& value : selection._customization.getValues() )
        {
            float32              number = value._number._x;
            const ScopedEditorID idScope( value._parameter.c_str() );
            EditorWidgets::drawPropertyRowLabel( value._parameter.c_str() ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
            if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), &number, CharacterEditorPanelInternal::kDragSpeed ) )
                (void)appearance.setNumber( value._parameter, number ); // 같은 값이면 false 이고 그대로 둔다
        }
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SlidersColoursAndChoicesOfTheSchemaAre" ) );
    }

    void CharacterEditorPanel::drawCustomizationSliders( const AppearanceSelection& selection )
    {
        // 스키마는 선택의 것, 없으면 기준 프리셋(없으면 미리보기 몸 프리셋)의 것이다(`findCustomizationSchema`).
        AppearanceEditModel&          appearance = _document.getAppearanceModel();
        const CustomizationSchemaDef* pSchema    = _document.findCustomizationSchema( selection );
        if ( pSchema == nullptr )
        {
            _bCustomizationActive = SW_FALSE;
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "NoCustomizationSchemaForThisSelectionLoadThe" ) );
            return;
        }
        CustomizationValueSet normalized;
        (void)pSchema->normalize( selection._customization, normalized, nullptr ); // 옛 판 값도 올려 보인다. 더 새 판이면 기본값
        bool          bAnyActive   = false;
        bool          bFirstSlider = true;
        hashed_string category{};
        bool          bFirst = true;
        for ( const CustomizationParamDef& param : pSchema->_listParameter )
        {
            if ( param.isActive( *pSchema, normalized ) == false )
                continue;
            if ( bFirst || param._category != category )
            {
                category = param._category;
                bFirst   = false;
                ImGui::SeparatorText( category.empty() ? "General" : category.c_str() );
            }
            const CustomizationValue* pValue = normalized.findValue( param._name );
            const ScopedEditorID      idScope( param._name.c_str() );
            switch ( param._kind )
            {
                case CustomizationKind::Slider:
                {
                    float32 number = pValue != nullptr ? pValue->_number._x : param._default;
                    EditorWidgets::drawPropertyRowLabel( param._name.c_str() ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
                    if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##value" ), &number, param._min, param._max ) )
                        appearance.setNumberSymmetric( pSchema->_listParameter, param, number );
                    bAnyActive = bAnyActive || ImGui::IsItemActive();
                    if ( bFirstSlider )
                        EditorAutomationTags::record( "charactereditor.slider.first" ); // 첫 슬라이더 — 자동화가 누를 자리(마지막 것은 스키마가 길면 접힌 아래다)
                    bFirstSlider = false;
                    break;
                }
                case CustomizationKind::Color:
                {
                    const float4 current     = pValue != nullptr ? pValue->_number : param._defaultColor;
                    float32      arrColor[4] = { current._x, current._y, current._z, current._w };
                    EditorWidgets::drawPropertyRowLabel( param._name.c_str() );
                    if ( EditorWidgets::colorEdit4( SW_WIDGET_ID( "##value" ), arrColor ) )
                    {
                        const float4 edited{ arrColor[0], arrColor[1], arrColor[2], arrColor[3] };
                        appearance.setColorSymmetric( pSchema->_listParameter, param, edited );
                    }
                    bAnyActive = bAnyActive || ImGui::IsItemActive();
                    break;
                }
                case CustomizationKind::Choice:
                case CustomizationKind::Attachment:
                {
                    const hashed_string current = pValue != nullptr ? pValue->_option : param._defaultOption;
                    if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( param._name.c_str(), current.empty() ? "(none)" : current.c_str() ) )
                    {
                        for ( const CustomizationOptionDef& option : param._listOption )
                        {
                            if ( EditorWidgets::drawSelectable( { option._name.empty() ? "(none)" : option._name.c_str(), option._name == current } ) )
                                (void)appearance.setOption( param._name, option._name ); // 같은 값이면 false 이고 그대로 둔다
                        }
                    }
                    break;
                }
            }
        }
        _bCustomizationActive = bAnyActive;
    }

    void CharacterEditorPanel::drawExplanation()
    {
        const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdPlugin", "WhyDoesItLookLikeThisRules" ), EditorTreeNodeFlags::DefaultOpen } );
        if ( section.isOpen() == false )
            return;
        if ( _document.isDatabaseLoaded() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "LoadAppearanceDataToSeeWhichRulesHid" ) );
            return;
        }
        // 기준 프리셋이 칸 · 몸 종류의 시드라서, 없으면 펼칠 것이 없고 해석기가 칸마다 경고를 낸다 — 고르게 하고 넘어간다.
        if ( _document.hasBasePresetInData() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "PickABasePresetToSeeWhichRules" ) );
            return;
        }
        _document.refreshResolvedPreview(); // 선택 · 데이터가 바뀔 때만 다시 푼다
        const ResolvedAppearance&        resolved = _document.getResolvedPreview();
        const AppearanceSelectionReport& report   = _document.getResolvedReport();

        if ( report._bUnknownBasePreset == SW_TRUE )
            EditorThemeUtil::textWarning( "Base preset is not in the data" );
        for ( const hashed_string& dropped : report._listDroppedParameter )
        {
            EditorThemeUtil::textWarning( SW_LOCKEYFORMAT( "EdPluginFormat", "Dropped", TextArgumentList().addText( "dropped", dropped.c_str() ) ).c_str() );
        }
        for ( const hashed_string& clamped : report._listClampedParameter )
        {
            EditorThemeUtil::textWarning( SW_LOCKEYFORMAT( "EdPluginFormat", "Clamped", TextArgumentList().addText( "clamped", clamped.c_str() ) ).c_str() );
        }
        for ( const AppearanceSelectionReport::SlotFallback& fallback : report._listSlotFallback )
        {
            EditorThemeUtil::textWarning( SW_LOCKEYFORMAT( "EdPluginFormat", "Slot", TextArgumentList().addText( "slot", fallback._slot.c_str() ).addText( "requestedItem", fallback._requestedItem.c_str() ).addText( "fallbackItem", fallback._fallbackItem.c_str() ).addText( "reason", getEnumName( fallback._reason ) ) ).c_str() );
        }
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##RuleTrace", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( CharacterEditorPanelInternal::kExplanationListLines ) }, ImGuiChildFlags_Borders ) )
        {
            if ( resolved._listTrace.empty() )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "NoRuleFired" ) );
            for ( const AppearanceTraceEntry& entry : resolved._listTrace )
            {
                ImGui::TextWrapped( "[%s] %s: %s", getEnumName( entry._step ), entry._source.c_str(), entry._message.c_str() );
            }
        }
    }

    void CharacterEditorPanel::drawFitCheck()
    {
        const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdPlugin", "FitCheckViewOnly" ) } );
        if ( section.isOpen() == false )
            return;
        if ( _document.hasFit() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "NoFitResultYetThePreviewSceneSolves" ) );
            return;
        }
        const FitCheckSummary& fit = _document.getFit();
        for ( const FitPartSummary& part : fit._listPart )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "CutVertsMovedMax", TextArgumentList().addText( "name", part._name.c_str() ).addInteger( "cutTriangleCount", static_cast<int64>( part._cutTriangleCount ) ).addInteger( "triangleCount", static_cast<int64>( part._triangleCount ) ).addDecimal( "cutRatio", static_cast<float64>( part._cutRatio * 100.0f ), 0 ).addInteger( "movedVertexCount", static_cast<int64>( part._movedVertexCount ) ).addDecimal( "maxDelta", static_cast<float64>( part._maxDelta ), 3 ) ).c_str() );
        }
        if ( fit.hasPenetration() == false )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "NoPenetration" ) );
        for ( const FitPenetrationSummary& penetration : fit._listPenetration )
        {
            EditorThemeUtil::textWarning( SW_LOCKEYFORMAT( "EdPluginFormat", "PenetrationPointsDepth", TextArgumentList().addText( "partA", penetration._partA.c_str() ).addText( "partB", penetration._partB.c_str() ).addInteger( "vertexCount", static_cast<int64>( penetration._vertexCount ) ).addDecimal( "maxDepth", static_cast<float64>( penetration._maxDepth ), 3 ) ).c_str() );
        }
        for ( const string& message : fit._listMessage )
        {
            ImGui::TextWrapped( "%s", message.c_str() );
        }
    }

    void CharacterEditorPanel::drawPresetRow()
    {
        const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdPlugin", "PresetsUserData" ), EditorTreeNodeFlags::DefaultOpen } );
        if ( section.isOpen() == false )
            return;
        CharacterEditorPaths& paths = _document.getMutablePaths();
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "LoadPresets" ) } ) )
            _document.loadPresets();
        EditorChrome::setNextItemWidthColumns( 24.0f );
        EditorWidgets::inputText( SW_WIDGET_ID( "##PresetName" ), paths._presetName );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.isDatabaseLoaded() == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "SaveAsPreset" ) } ) )
                _document.savePreset();
            EditorAutomationTags::record( "charactereditor.savePreset" );
        }
        if ( _document.getAppearanceModel().isUnsaved() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(unsaved)" );
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.isDatabaseLoaded() == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "SaveThumbnail" ) } ) )
                saveThumbnail();
        }
        EditorAutomationTags::record( "charactereditor.saveThumbnail" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "StoresThePreviewTabSPictureIn" ) );

        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##PresetList", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( CharacterEditorPanelInternal::kPresetListLines ) }, ImGuiChildFlags_Borders ) )
        {
            for ( const UserAppearancePresetRecord& preset : _document.getPresetStore().getPresets() )
            {
                if ( EditorWidgets::drawSelectable( { preset._name.c_str() } ) )
                    _document.applyPreset( string_view( preset._name ) );
            }
        }
    }

    void CharacterEditorPanel::drawDataPresetRow()
    {
        const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdPlugin", "DataPresetSceneUse" ), EditorTreeNodeFlags::DefaultOpen } );
        if ( section.isOpen() == false )
            return;
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "ASceneSCharacterAppearanceComponentNamesThis" ) );
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        CharacterEditorPaths& paths = _document.getMutablePaths();
        EditorWidgets::inputText( SW_WIDGET_ID( "##ExportFolder" ), paths._exportFolder );
        EditorAutomationTags::record( "charactereditor.exportFolder" );
        EditorChrome::setNextItemWidthColumns( 24.0f );
        EditorWidgets::inputText( SW_WIDGET_ID( "##ExportID" ), paths._exportID );
        EditorAutomationTags::record( "charactereditor.exportID" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.isDatabaseLoaded() == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "ExportDataPreset" ) } ) && _document.exportDataPreset() )
                ++_published._exportCount;
            EditorAutomationTags::record( "charactereditor.exportPreset" );
        }
    }

    // 패널이 그릴 때 게시한 값이라 닫힌 패널도 읽는다(지난 그리기의 값).
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyLayerCount, "Editor.CharacterEditorBodyLayerCount", "Skin layers in the Character Editor appearance selection (published while the Body tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_bodyLayerCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyHiddenSlots, "Editor.CharacterEditorBodyHiddenSlots", "Slots the player hid in the Character Editor selection (published while the Body tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_bodyHiddenSlotCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyDataDirty, "Editor.CharacterEditorBodyDataDirty", "1 while the body data files (channel mapping, body profiles, sections) have unsaved edits",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_bodyDataDirty, Simulation );
    // shortcut: 아래 둘은 참조 0 예외(Scripts/lint/rules/feature_refs/FeatureRefs.json)에 올라 있어 feature-refs 정규식이 읽는 SW_AUTOMATION_WATCH 꼴로 둔다. 정규식이 패널 매크로를 읽게 되면 옮긴다.
    SW_AUTOMATION_WATCH( editorCharacterEditorBodyDataSerializeMicros, "Editor.CharacterEditorBodyDataSerializeMicros",
                         "Microseconds the last body data edit spent writing the file text again (largest of the three files, published while the Body tab draws)",
                         (&EditorPanelWatch::readField<CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_bodyDataSerializeMicros, false>), Simulation );
    SW_AUTOMATION_WATCH( editorCharacterEditorPenetrationMarks, "Editor.CharacterEditorPenetrationMarks", "Penetration points the Character Editor preview drew last frame (red crosses on the body)",
                         (&EditorPanelWatch::readField<CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_penetrationMarkCount, false>), Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBoneCount, "Editor.CharacterEditorBoneCount", "Bones of the skeleton the Character Editor has loaded",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_boneCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorStatusSet, "Editor.CharacterEditorStatusSet", "1 while the Character Editor status line holds a message (an edit error or progress)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_statusSet, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSocketCount, "Editor.CharacterEditorSocketCount", "Sockets in the socket file the Character Editor has loaded",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_socketCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorEquippedSlotCount, "Editor.CharacterEditorEquippedSlotCount", "Slots that hold an item in the appearance selection",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_equippedSlotCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorExportCount, "Editor.CharacterEditorExportCount", "Data presets the Character Editor exported in this run",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_exportCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPresetCount, "Editor.CharacterEditorPresetCount", "Presets in the Character Editor's preset store",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_presetCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewAssembleCount, "Editor.CharacterEditorPreviewAssembleCount",
                                         "Times the Character Editor preview body was assembled (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_previewAssembleCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewPickVertices, "Editor.CharacterEditorPreviewPickVertices",
                                         "Mesh vertices of the Character Editor preview body and its part objects (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_previewPickVertexCount, Render );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyPickCount, "Editor.CharacterEditorBodyPickCount", "Surface picks (skin layer placement or section) the Character Editor hit on the posed body or a part in the preview viewport",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_bodyPickCount, Render );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSocketGizmoPlaced, "Editor.CharacterEditorSocketGizmoPlaced", "1 while the Character Editor preview holds the gizmo on the selected socket",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_socketGizmoPlaced, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSelectedSocketX, "Editor.CharacterEditorSelectedSocketX", "Local translation x (m) of the socket selected in the Character Editor",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_selectedSocketX, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewClipPlaying, "Editor.CharacterEditorPreviewClipPlaying", "1 while the Character Editor preview body plays the selected clip (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::WatchValues::_clipPlaying, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewViewportOrbitDistance, "Editor.PreviewViewportOrbitDistance",
                         "Orbit distance of the Character Editor preview viewport camera (wheel zoom shrinks it)", &CharacterEditorPanelInternal::readPreviewOrbitDistance, Simulation );

    // 문서 · 미리보기 씬 동기화 · 썸네일 · 감시 값(ImGui 없음)
    SW_EDITOR_PANEL( CharacterEditorPanel, CharacterEditorPanel::kPanelID, EditorPanelCategory::Custom, Extension );

    SW_AUTOMATION_BLOCKER( characterEditorThumbnail, "CharacterEditorThumbnail", &CharacterEditorPanelInternal::readThumbnailCapture, Finish );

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

    CharacterEditorPanel::CharacterEditorPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnOpen, CharacterEditorPanelInternal::kInitialSize }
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
        , _socketFrame{ make_unique<SocketPreviewPose>() }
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
        const bool         bFrame = pBody != nullptr && tryGetSocketGizmoFrame( *pBody, desiredWorld, parentWorld );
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
            for ( uint32 element = 0; element < CharacterEditorPanelInternal::kMatrixElementCount && bMoved == false; ++element )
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

    bool CharacterEditorPanel::tryGetSocketGizmoFrame( const GameObject& body, float4x4& outWorld, float4x4& outParentWorld ) const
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

    bool CharacterEditorPanel::tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, 1.0f, 0.0f };
        outRadius = CharacterEditorPanelInternal::kPreviewFrameRadius;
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
        using Internal                          = CharacterEditorPanelInternal;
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
            const float4x4       world     = unitTransform * bodyWorld;
            const bool           bSelected = socket._name == selectedSocket;
            const float32        length    = bSelected ? Internal::kSelectedSocketAxisLength : Internal::kSocketAxisLength;
            const float3         origin    = world.getTranslation();
            const quaternion     rotation  = world.getRotationLossy();
            EditorVisualizerLine prototype{};
            prototype._color = float4{ 1.0f, 1.0f, 1.0f, bSelected ? 1.0f : Internal::kSocketAxisAlpha };
            EditorVisualizerGeometryUtil::appendAxes( _previewState._listSocketAxisLine, origin, rotation, length, prototype );
        }
    }

    void CharacterEditorPanel::gatherPenetrationPoints( const GameObject& body )
    {
        using Internal                         = CharacterEditorPanelInternal;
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
                EditorVisualizerGeometryUtil::appendCross( _previewState._listPenetrationLine, float3::transform( point, world ), Internal::kPenetrationMarkLength, prototype );
            }
        }
    }

    void CharacterEditorPanel::gatherBodyPickOutline( const GameObject& body )
    {
        using Internal = CharacterEditorPanelInternal;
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
            EditorVisualizerGeometryUtil::appendCross( _previewState._listPickLine, _bodyPickMarker, Internal::kPickMarkLength, highlight );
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
        using Internal          = CharacterEditorPanelInternal;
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
