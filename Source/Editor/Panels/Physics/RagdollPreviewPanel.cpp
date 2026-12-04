#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/PropertyGrid/EditorPropertyGrid.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Panels/Physics/Model/RagdollPreviewViewModel.h"
#include "Editor/Panels/Scene/Model/PropertyShapeValue.h"
#include "Editor/Viewport/EditorProjectedLineRenderer.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/Model/Gizmo/EditorHandleDragTracker.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Reflection/EnumNameCache.h"

#include "EngineDev/Automation/AutomationWatchRegistration.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class RagdollPreviewPanel
     * @brief 연 물리 에셋을 미리보기 씬의 몸(프리팹 루트의 `SkeletalMeshComponent`)에 래그돌(`RagdollComponent`)로 걸고, 바디 · 관절을 보이며 물리 시험을 돌립니다.
     * @details 보기 전용 문서다 — 물리 에셋은 이 창이 저장하지 않는다. 물리 에셋은 스켈레톤을 모르므로 입힐 몸(프리팹)을 사람이 고른다. 몸의 루트에 스켈레탈 메시가 있어야 하고
     *          에셋의 뼈 이름이 그 스켈레톤에 있어야 바디가 선다(없으면 래그돌 빌더가 오류를 남기고 아무것도 만들지 않는다). 몸에 `RagdollComponent` 가 없으면 창이 붙이고,
     *          있어도 물리 에셋 경로는 열린 문서로 바꾼다. 미리보기 정책은 틱 + 물리 + 플레이다(`getPreviewPolicy`) — 컴포넌트의 `onBeginPlay` 가 돌아야 바디가 선다.
     */
    class RagdollPreviewPanel : public EditorPreviewPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "ragdoll_preview";

        RagdollPreviewPanel();

        const utf8* getPanelTitle() const override { return "Ragdoll Preview"; }
        void        drawDocumentContent() override;
        /** @brief 고친 물리 에셋 원문을 씁니다. 저장한 파일을 공유 캐시가 다시 읽고(`onDocumentSaved`) 몸을 다시 놓는다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 지난 그리기에 세운 셰이프 크기 손잡이 수입니다(감시 값 `Editor.RagdollShapeHandleCount`). */
        uint32 getShapeHandleCount() const { return static_cast<uint32>( _listShapeHandle.size() ); }

        /** @brief 문서에서 읽은 물리 에셋의 바디 수입니다. 문서를 읽지 못했으면 false 입니다(감시 값 `Editor.RagdollPreviewDocumentBodies`). */
        [[nodiscard]] bool findDocumentBodyCount( uint32& outCount ) const;
        /** @brief 미리보기 몸의 래그돌이 만든 바디 수입니다. 몸이 없거나 래그돌이 아직 서지 않았으면 false 입니다(감시 값 `Editor.RagdollPreviewBuiltBodies`). */
        [[nodiscard]] bool findBuiltBodyCount( uint32& outCount ) const;
        /** @brief 미리보기 몸의 래그돌 상태(`RagdollState` 의 번호)입니다. 몸이 없으면 false 입니다(감시 값 `Editor.RagdollPreviewState`). */
        [[nodiscard]] bool findRagdollState( RagdollState& outState ) const;

    protected:
        /** @brief 틱 + 물리 + 플레이, 고정 스텝은 촘촘히(관절 한계를 보려는 창이다). */
        ScenePreviewPolicy getPreviewPolicy() const override;
        /** @brief 바닥 면이 y = 0 이다(몸의 발이 닿는 높이). */
        EditorPreviewEnvironment getPreviewEnvironment() const override;

    private:
        bool                canAcceptDocumentPath( string_view assetPath ) const override;
        ToolAssetLoadResult loadDocument( string_view path ) override;
        string              captureDocumentText() const override { return _model.captureText(); }
        void                applyDocumentText( string_view text ) override { _model.applyText( text ); }
        /** @brief 바디 편집 칸(고른 바디의 프로퍼티 · 복사 · 빼기)을 그립니다. 고칠 수 없는 에셋이면 까닭을 보인다. */
        void drawBodyEditor();
        void onBodyPropertyEdited( const PropertyInfo& property );
        /** @brief 고른 바디의 셰이프 크기 손잡이를 뷰포트 이미지 위에 그리고 끌기를 명령으로 냅니다. 손잡이가 마우스를 가져가면 다음 그리기의 궤도 카메라가 물러난다. */
        void drawShapeHandles( const float4x4& viewProjection, const float2& imagePosition, const float2& imageSize );
        /** @brief 정적 바닥 바디를 세운다. 몸은 "Spawn" 을 누르면 놓는다. */
        void populatePreviewScene( Scene& scene ) override;
        /** @brief 맞춤(F)과 창을 처음 열 때의 카메라가 담을 구입니다. */
        bool findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;
        void drawBodyTable();
        /** @brief 뷰포트 이미지 위에 스켈레톤 · 바디 셰이프 · 관절을 선으로 겹쳐 그립니다. */
        void drawOverlay();

    private:
        RagdollPreviewViewModel                              _model;
        RagdollPreviewState                                  _ragdollState; ///< 프레임마다 다시 채운다(값만)
        EditorPropertyGrid                                   _grid;
        EditorHandleDragTracker<PropertyShapeHandle>         _handleTracker;
        vector<PropertyShapeHandle>                          _listShapeHandle;   ///< 이번 그리기의 손잡이(재사용 버퍼)
        vector<EditorHandleDragCommand<PropertyShapeHandle>> _listHandleCommand; ///< 이번 그리기의 명령(재사용 버퍼)
        bool                                                 _bHandleCapturing;  ///< NOLINT(sw-bool-flag): 손잡이가 마우스를 가져갔다 — 다음 그리기의 궤도 카메라를 막는다
    };

    namespace
    {
        struct RagdollPreviewPanelInternal
        {
            /// @brief 물리 에셋 파일의 접미사입니다(이 창이 문서로 받는 `Data` 종류의 파일).
            static constexpr string_view kDocumentSuffix = ".physics.xml";
            /// @brief 몸을 중심으로 화면에 담을 높이(미터)입니다 — 사람 크기 몸 하나가 들어간다.
            static constexpr float32 kFrameCenterHeight = 1.0f;
            /// @brief 화면에 담을 반지름(미터)입니다.
            static constexpr float32 kFrameRadius = 2.5f;
            /// @brief 바디 표의 높이(96 DPI 기준 픽셀)입니다.
            static constexpr EditorPx kTableHeight{ 120.0f };
            /// @brief 충격 슬라이더의 위쪽 끝(N*s)입니다 — 사람 크기 몸이 눈에 띄게 날아가는 값이다.
            static constexpr float32 kMaxImpulse = 400.0f;
            /// @brief 물리의 고정 스텝(초)입니다 — 엔진 기본보다 촘촘해 관절 한계가 덜 뚫린다(정책 `_fixedStepOverride`).
            static constexpr float32 kFixedStepSeconds = 1.0f / 120.0f;
            /// @brief 바디 편집 칸의 폭(글자 수)입니다. 창 폭이 이 두 배보다 좁으면 편집 칸이 뷰포트 아래로 내려간다.
            static constexpr float32 kEditorColumns = 48.0f;
            /// @brief 셰이프 손잡이 사각형의 반 변과 집을 수 있는 마우스 거리(픽셀)입니다 — 씬 뷰 모양 손잡이(`PropertyShapeTool`)와 같다.
            static constexpr float32 kHandleHalfSize   = 4.0f;
            static constexpr float32 kHandlePickRadius = 9.0f;

            /** @brief 시나리오가 손잡이를 누를 수 있도록 화면 사각형을 기록합니다(`ragdoll.shapeHandle.<자리>`). */
            static void recordHandle( size_t handleIndex, const ImVec2& screen )
            {
                if ( EditorAutomationMarks::isEnabled() == false )
                    return;
                StringBuilder<constant::buffer::kMax64> key;
                key.appendFormat( "ragdoll.shapeHandle.%#", handleIndex );
                const string keyText{ key.view() };
                EditorAutomationMarks::recordRect( keyText.c_str(), float2{ screen.x - kHandleHalfSize, screen.y - kHandleHalfSize }, float2{ screen.x + kHandleHalfSize, screen.y + kHandleHalfSize } );
            }

            [[nodiscard]] static bool readShapeHandleCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RagdollPreviewPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getShapeHandleCount() );
                return true;
            }

            /// @brief 겹침 선 색입니다.
            /** @brief 열린 래그돌 미리보기 창입니다. 닫혔으면 nullptr 입니다. */
            [[nodiscard]] static const RagdollPreviewPanel* findOpenPanel()
            {
                return EditorPanelRegistrySubsystem::findOpenPanelInEditorScope<RagdollPreviewPanel>();
            }

            [[nodiscard]] static bool readDocumentBodies( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RagdollPreviewPanel* pPanel = findOpenPanel();
                uint32                     count{ 0 };
                if ( pPanel == nullptr || pPanel->findDocumentBodyCount( count ) == false )
                    return false;
                outValue = static_cast<float64>( count );
                return true;
            }

            [[nodiscard]] static bool readBuiltBodies( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RagdollPreviewPanel* pPanel = findOpenPanel();
                uint32                     count{ 0 };
                if ( pPanel == nullptr || pPanel->findBuiltBodyCount( count ) == false )
                    return false;
                outValue = static_cast<float64>( count );
                return true;
            }

            [[nodiscard]] static bool readRagdollState( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
            {
                const RagdollPreviewPanel* pPanel = findOpenPanel();
                RagdollState               state{};
                if ( pPanel == nullptr || pPanel->findRagdollState( state ) == false )
                    return false;
                outValue.setEnum( state );
                return true;
            }

            [[nodiscard]] static bool readPreviewSceneFrames( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RagdollPreviewPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getPreviewViewport().getSubmittedFrameCount() );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( RagdollPreviewPanel, RagdollPreviewPanel::kPanelID, EditorPanelCategory::Tool, 1340 );
    SW_AUTOMATION_WATCH( editorRagdollPreviewDocumentBodies, "Editor.RagdollPreviewDocumentBodies",
                         "Bodies of the physics asset open in the Ragdoll Preview panel (fails while the panel is closed or the asset was not read)",
                         &RagdollPreviewPanelInternal::readDocumentBodies, Simulation );
    SW_AUTOMATION_WATCH( editorRagdollPreviewBuiltBodies, "Editor.RagdollPreviewBuiltBodies",
                         "Bodies the preview body's ragdoll built (fails while the panel is closed, there is no body or the ragdoll is not up yet)",
                         &RagdollPreviewPanelInternal::readBuiltBodies, Simulation );
    SW_AUTOMATION_WATCH( editorRagdollShapeHandleCount, "Editor.RagdollShapeHandleCount", "Shape size handles of the body picked in the Ragdoll Preview panel (fails while the panel is closed)",
                         &RagdollPreviewPanelInternal::readShapeHandleCount, Simulation );
    SW_AUTOMATION_WATCH( editorRagdollPreviewState, "Editor.RagdollPreviewState", "RagdollState name of the preview body (fails while there is no body)",
                         &RagdollPreviewPanelInternal::readRagdollState, Simulation );
    SW_AUTOMATION_WATCH( editorRagdollPreviewSceneFrames, "Editor.RagdollPreviewSceneFrames", "Frames the Ragdoll Preview panel asked the renderer to draw its preview scene",
                         &RagdollPreviewPanelInternal::readPreviewSceneFrames, Render );

    RagdollPreviewPanel::RagdollPreviewPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _ragdollState{}
        , _grid{}
        , _handleTracker{}
        , _listShapeHandle{}
        , _listHandleCommand{}
        , _bHandleCapturing{ false }
    {
        _model.registerDocumentEditRecorder( getDocumentEditRecorder() );
    }

    bool RagdollPreviewPanel::saveDocument( AssetWriter& writer )
    {
        return _model.saveDocument( writer );
    }

    void RagdollPreviewPanel::onBodyPropertyEdited( const PropertyInfo& property )
    {
        _model.commitBodyProperty( property );
    }

    void RagdollPreviewPanel::drawBodyEditor()
    {
        if ( _model.isEditable() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPhysicsAsset", "NotEditable" ) );
            return;
        }
        if ( _model.getBaseID().empty() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "InheritsFrom", TextArgumentList().addText( "base", _model.getBaseID().c_str() ) ).c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdText", "InheritsFromTip" ) );
        }
        if ( _model.editSelectedBody() == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPhysicsAsset", "SelectBody" ) );
            return;
        }
        const bool bDuplicate = EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Duplicate" ), "DuplicateBody" ) } );
        EditorAutomationMarks::record( "ragdoll.duplicateBody" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPhysicsAsset", "DuplicateBodyTip" ) );
        ImGui::SameLine();
        bool bRemove = false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _model.getBodyRows().size() < 2 );
            bRemove                               = EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "RemoveBody" ) } );
        }
        EditorAutomationMarks::record( "ragdoll.removeBody" );
        _grid.drawSearchBar( "ragdoll.search" );
        EditorPropertyGridTarget target{};
        target._pInstance = _model.editSelectedBody();
        target._pType     = RagdollPreviewViewModel::getBodyType();
        target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &RagdollPreviewPanel::onBodyPropertyEdited, this );
        _grid.drawProperties( target, nullptr, _model.collectHiddenProperties() );
        // 원소 주소가 바뀌는 편집은 그리드를 다 그린 뒤에 한다
        if ( bDuplicate )
            _model.duplicateSelectedBody();
        else if ( bRemove )
            _model.removeSelectedBody();
    }

    void RagdollPreviewPanel::drawShapeHandles( const float4x4& viewProjection, const float2& imagePosition, const float2& imageSize )
    {
        using Internal = RagdollPreviewPanelInternal;
        _model.gatherShapeHandles( getPreviewScene(), _listShapeHandle );
        const bool bAvailable = _handleTracker.isDragging() || _listShapeHandle.empty() == false;
        Ray        ray{};
        const bool bRay = bAvailable && EditorViewportProjectionUtil::makeMouseRay( viewProjection.inverse(), imagePosition, imageSize, ray );
        _listHandleCommand.clear();
        const bool bWasDragging = _handleTracker.isDragging();
        (void)_handleTracker.step( bAvailable, ImGui::IsMouseDown( ImGuiMouseButton_Left ), bRay ? &ray : nullptr, _listHandleCommand ); // 이어지는지는 isDragging 이 답한다
        for ( const EditorHandleDragCommand<PropertyShapeHandle>& command : _listHandleCommand )
        {
            if ( command._kind == EditorDragCommandKind::Drag )
                _model.dragShapeHandle( command._handle, command._ray );
        }
        if ( bWasDragging && _handleTracker.isDragging() == false )
            _model.commitShapeDrag(); // 끌기 하나가 되돌리기 하나다(바뀌지 않았으면 기록이 없다)

        const ImVec2               mouse           = ImGui::GetMousePos();
        const PropertyShapeHandle& active          = _handleTracker.getActive();
        const PropertyShapeHandle* pHovered        = nullptr;
        float32                    hoveredDistance = Internal::kHandlePickRadius;
        for ( size_t handleIndex = 0; handleIndex < _listShapeHandle.size(); ++handleIndex )
        {
            const PropertyShapeHandle& handle = _listShapeHandle[handleIndex];
            ImVec2                     screen;
            if ( EditorViewportProjectionUtil::projectHandle( viewProjection, handle._center, handle._direction, handle._position, imagePosition, imageSize, screen ) == false )
                continue;
            Internal::recordHandle( handleIndex, screen );
            const bool    bActive  = _handleTracker.isDragging() && handle.isSameHandle( active );
            const float32 dx       = mouse.x - screen.x;
            const float32 dy       = mouse.y - screen.y;
            const float32 distance = ::sqrtf( dx * dx + dy * dy );
            if ( _handleTracker.isDragging() == false && bRay && ImGui::IsWindowHovered() && distance <= hoveredDistance )
            {
                hoveredDistance = distance;
                pHovered        = &handle;
            }
            const bool   bHighlight = bActive || pHovered == &handle;
            const float2 half{ Internal::kHandleHalfSize, Internal::kHandleHalfSize };
            const ImVec2 min{ screen.x - half._x, screen.y - half._y };
            const ImVec2 max{ screen.x + half._x, screen.y + half._y };
            ImGui::GetWindowDrawList()->AddRectFilled( min, max, EditorColorUtil::toImU32( bHighlight ? SW_THEME_COLOR( "Viewport", "SelectionOutline" ) : SW_THEME_COLOR( "Base", "Text" ) ) );
            ImGui::GetWindowDrawList()->AddRect( min, max, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "HandleOutline" ) ) );
        }
        _bHandleCapturing = _handleTracker.isDragging() || pHovered != nullptr;
        if ( pHovered != nullptr && EditorInputGUI::readPointer().wasPressed( EditorMouseButton::Left ) )
            _handleTracker.press( GameObjectHandle{}, *pHovered, _listHandleCommand );
    }

    ScenePreviewPolicy RagdollPreviewPanel::getPreviewPolicy() const
    {
        ScenePreviewPolicy policy = EditorPreviewPanel::getPreviewPolicy();
        policy._bPhysics          = true;
        policy._bPlay             = true; // 래그돌 · 강체의 onBeginPlay 가 돌아야 바디가 선다
        policy._fixedStepOverride = Duration::fromSeconds( RagdollPreviewPanelInternal::kFixedStepSeconds );
        return policy;
    }

    EditorPreviewEnvironment RagdollPreviewPanel::getPreviewEnvironment() const
    {
        EditorPreviewEnvironment environment;
        environment._floorHeight = 0.0f; // 보이는 바닥이 정적 바디의 위 면과 같은 높이다
        return environment;
    }

    void RagdollPreviewPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( "ragdoll" );

        if ( getLoadedAssetPath().empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLabel", "OpenAPhysicsXmlPhysicsAssetPickA" ) );
            return;
        }

        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Reload" ) } ) )
        {
            reloadDocument();
            _model.requestRespawn(); // 다시 읽은 에셋으로 몸을 다시 놓는다
        }
        EditorAutomationMarks::record( "ragdoll.reload" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "ReadThePhysicsAssetFileAgainAfter" ) );

        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "BodyPrefabSkeletalMeshOnItsRoot" ) );
        (void)EditorWidgets::drawTextField( "##ragdollPreview.body", _model.editBodyPrefabPath(), EditorWidth::fill() );
        EditorAutomationMarks::record( "ragdoll.bodyField" );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Spawn" ) } ) )
            _model.commitBodyPrefabPath();
        EditorAutomationMarks::record( "ragdoll.spawn" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PlaceTheBodyInThePreviewSceneAlt" ) );

        if ( isDocumentLoadFailed() == false ) // 에셋을 읽지 못했으면 몸을 놓지 않는다
            _model.syncBody( getPreviewScene(), getLoadedAssetPath() );
        _model.gatherRagdoll( getPreviewScene(), _ragdollState );
        if ( _ragdollState._bHasRagdoll != SW_FALSE )
        {
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Ragdoll" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Ragdoll" ) } ) )
                _model.startRagdoll( getPreviewScene() );
            EditorAutomationMarks::record( "ragdoll.drop" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TurnEveryBodyDynamicTheBodyFalls" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Impulse" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Impulse" ) } ) )
                _model.applyImpulse( getPreviewScene() );
            EditorAutomationMarks::record( "ragdoll.impulse" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "GoRagdollAndPushThePickedBody" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Partial" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Partial" ) } ) )
                _model.startPartialRagdoll( getPreviewScene() );
            EditorAutomationMarks::record( "ragdoll.partial" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "OnlyTheBodiesUnderTheRagdollS" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Release" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Release" ) } ) )
                _model.stopPartialRagdoll( getPreviewScene() );
            EditorAutomationMarks::record( "ragdoll.release" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "EndThePartialRagdollAndBlendBack" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Reset" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Reset" ) } ) )
                _model.requestRespawn(); // 다음 그리기가 몸을 처음 자세로 다시 놓는다
            EditorAutomationMarks::record( "ragdoll.reset" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PlaceTheBodyAgainInItsStart" ) );
            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "ImpulseNS" ) );
            EditorWidth::measured( ImGui::GetContentRegionAvail().x * 0.5f ).applyToNextItem();
            (void)EditorWidgets::sliderFloat( SW_WIDGET_ID( "##ImpulseNs" ), &_model.editImpulse(), 0.0f, RagdollPreviewPanelInternal::kMaxImpulse );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "StateBuiltBodiesAsleep", TextArgumentList().addText( "state", _ragdollState._pStateName ).addInteger( "bodyCount", static_cast<int64>( _ragdollState._listBuiltBody.size() ) ).addText( "settled", _ragdollState._bAsleep != SW_FALSE ? "yes" : "no" ) ).c_str() );
        }
        else
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoBodyYetEnterAPrefabPathAnd" ) );
        }

        (void)EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Skeleton" ), &_model.editDrawSkeleton() } );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdLabel", "Bodies" ) ) );
        (void)EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Bodies" ), &_model.editDrawBodies() } );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdLabel", "Joints" ) ) );
        (void)EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Joints" ), &_model.editDrawJoints() } );
        drawBodyTable();

        // 왼쪽은 미리보기, 오른쪽은 고른 바디의 편집 칸 — 좁은 창에서는 편집 칸이 뷰포트 아래로 내려간다.
        float2        viewSize    = computeViewportFillSize();
        const float32 editWidth   = EditorChrome::measureTextExtent( EditorTextExtent::ofText( RagdollPreviewPanelInternal::kEditorColumns, 0.0f ) ).x;
        const bool    bSideBySide = viewSize._x > editWidth * 2.0f;
        if ( bSideBySide )
            viewSize._x -= editWidth + ImGui::GetStyle().ItemSpacing.x;
        else
            viewSize._y *= 0.5f;
        drawPreviewViewport( viewSize, _bHandleCapturing ); // 손잡이 위에서는 궤도 카메라가 물러난다
        drawOverlay();
        EditorAutomationMarks::record( "ragdoll.previewScene" );
        if ( bSideBySide )
            ImGui::SameLine();
        {
            const EditorChildScope childScope = EditorWidgets::beginChild( "##ragdollBodyEditor", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( viewSize._y ) }, ImGuiChildFlags_Borders );
            drawBodyEditor();
        }
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void RagdollPreviewPanel::drawBodyTable()
    {
        const vector<RagdollPreviewBodyRow>& listBodyRow = _model.getBodyRows();
        if ( listBodyRow.empty() )
            return;
        const float32 height = RagdollPreviewPanelInternal::kTableHeight.toScreen();
        // 줄 전체가 고르기다 — 몸의 칸 경계(양쪽 4 px × 모니터 DPI)가 누름을 먹지 않게 칸 폭은 머리에서만 끈다.
        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
        if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##ragdollPreview.bodies", { { "Bone" }, { "Shapes" }, { "Mass" }, { "Joint" }, { "Hit zone" }, { "Physics" } }, kTableFlags,
                                                                             EditorSize{ EditorWidth::inherit(), EditorHeight::measured( height ) } ) )
        {
            for ( size_t rowIndex = 0; rowIndex < listBodyRow.size(); ++rowIndex )
            {
                const RagdollPreviewBodyRow& row = listBodyRow[rowIndex];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                {
                    const EditorIDScope idScope( static_cast<int>( rowIndex ) );
                    const bool          bSelected = _model.getSelectedBody() == static_cast<int32>( rowIndex );
                    if ( EditorWidgets::drawSelectable( { row._bone.c_str(), bSelected, EditorSelectableFlags::SpanAllColumns } ) )
                        _model.toggleSelectedBody( static_cast<int32>( rowIndex ) );
                    EditorAutomationMarks::recordFormat( "ragdoll.body.%#", rowIndex );
                }
                ImGui::TableSetColumnIndex( 1 );
                ImGui::TextUnformatted( row._shapes.c_str() );
                ImGui::TableSetColumnIndex( 2 );
                if ( row._mass > 0.0f )
                    ImGui::Text( "%.1f kg", row._mass );
                else
                    ImGui::TextDisabled( "auto" );
                ImGui::TableSetColumnIndex( 3 );
                // 첫 바디는 부모 쪽 바디가 없어 관절이 쓰이지 않는다(에셋 머리말).
                ImGui::TextUnformatted( getEnumName( row._jointType ) );
                ImGui::TableSetColumnIndex( 4 );
                ImGui::TextUnformatted( row._hitZone.empty() ? "-" : row._hitZone.c_str() );
                ImGui::TableSetColumnIndex( 5 );
                if ( rowIndex < _ragdollState._listBuiltBody.size() )
                {
                    const RagdollPreviewBuiltBody& body = _ragdollState._listBuiltBody[rowIndex];
                    ImGui::Text( "%.2f %s", body._weight, body._bDynamic != SW_FALSE ? "dynamic" : "kinematic" );
                }
                else
                {
                    ImGui::TextDisabled( "-" );
                }
            }
        }
        EditorAutomationMarks::record( "ragdoll.bodyTable" );
    }

    void RagdollPreviewPanel::drawOverlay()
    {
        const float2 imagePosition = getPreviewViewport().getImagePosition();
        const float2 imageSize     = getPreviewViewport().getImageSize();
        if ( _ragdollState._bHasRagdoll == SW_FALSE || imageSize._x <= 0.0f || imageSize._y <= 0.0f )
            return;
        float4x4 viewProjection{};
        float3   eye{};
        getPreviewViewport().computeViewProjection( imageSize._x / imageSize._y, viewProjection, eye );
        ImDrawList* pDrawList = ImGui::GetWindowDrawList();
        pDrawList->PushClipRect( ImVec2( imagePosition._x, imagePosition._y ), ImVec2( imagePosition._x + imageSize._x, imagePosition._y + imageSize._y ), true );
        EditorProjectedLineRenderer renderer( pDrawList, viewProjection, imagePosition, imageSize );
        RagdollPreviewOverlayColors colors;
        colors._bone          = SW_THEME_COLOR( "Viewport", "Bone" ).toFloat4();
        colors._joint         = SW_THEME_COLOR( "Viewport", "Joint" ).toFloat4();
        colors._selectedJoint = SW_THEME_COLOR( "Viewport", "BoneSelected" ).toFloat4();
        _model.drawOverlay( getPreviewScene(), renderer, colors );
        drawShapeHandles( viewProjection, imagePosition, imageSize );
        pDrawList->PopClipRect();
    }

    bool RagdollPreviewPanel::findDocumentBodyCount( uint32& outCount ) const
    {
        if ( getLoadedAssetPath().empty() || isDocumentLoadFailed() )
            return false;
        outCount = static_cast<uint32>( _model.getBodyRows().size() );
        return true;
    }

    bool RagdollPreviewPanel::findBuiltBodyCount( uint32& outCount ) const
    {
        RagdollPreviewState state;
        _model.gatherRagdoll( getPreviewScene(), state );
        if ( state._listBuiltBody.empty() )
            return false;
        outCount = static_cast<uint32>( state._listBuiltBody.size() );
        return true;
    }

    bool RagdollPreviewPanel::findRagdollState( RagdollState& outState ) const
    {
        RagdollPreviewState state;
        _model.gatherRagdoll( getPreviewScene(), state );
        if ( state._bHasRagdoll == SW_FALSE )
            return false;
        outState = state._state;
        return true;
    }

    bool RagdollPreviewPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return StringUtil::endsWith( assetPath, RagdollPreviewPanelInternal::kDocumentSuffix );
    }

    ToolAssetLoadResult RagdollPreviewPanel::loadDocument( string_view path )
    {
        if ( path.empty() )
            return ToolAssetLoadResult::Missing;
        return _model.loadDocument( path );
    }

    void RagdollPreviewPanel::populatePreviewScene( Scene& scene )
    {
        _model.populateScene( scene );
    }

    bool RagdollPreviewPanel::findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, RagdollPreviewPanelInternal::kFrameCenterHeight, 0.0f };
        outRadius = RagdollPreviewPanelInternal::kFrameRadius;
        return true;
    }
} // namespace sw::editor
