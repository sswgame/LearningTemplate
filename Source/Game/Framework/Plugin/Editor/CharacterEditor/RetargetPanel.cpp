#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widgets/EditorVirtualList.h"
#include "Editor/Shell/Widgets/EditorWidgets.h"
#include "Editor/Viewport/EditorProjectedLineRenderer.h"

#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/RetargetPreviewViewModel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/RetargetProfileEditModel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/RetargetProfileInspection.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kDocumentPathColumns    = 48.0f; ///< 글자 칸 수
        constexpr float32 kNameInputColumns       = 21.0f;
        constexpr float32 kTranslationModeColumns = 27.0f;
        constexpr float32 kHeightRatioColumns     = 16.0f;
        constexpr float32 kPairBoneColumns        = 19.0f;
        constexpr float32 kMaxHeightRatio         = 10.0f;

        /** @brief 프로필의 표 @p shown 을 그대로 읽어 그리고, 고치는 순간(`edit`)에만 사본을 만듭니다(그리기마다 표를 복사하지 않는다). */
        template <typename T>
        class RetargetListEdit
        {
        public:
            explicit RetargetListEdit( const vector<T>& listShown )
                : _listShown{ listShown }
                , _listEdit{}
                , _bEditing{ SW_FALSE }
            {
            }

            /** @brief 고칠 사본입니다. 처음 부를 때 표를 복사합니다. */
            vector<T>& edit()
            {
                if ( _bEditing == SW_FALSE )
                {
                    _listEdit = _listShown;
                    _bEditing = SW_TRUE;
                }
                return _listEdit;
            }
            /** @brief 지금 보일 표입니다(고쳤으면 사본). */
            const vector<T>& view() const { return _bEditing == SW_TRUE ? _listEdit : _listShown; }
            /** @brief 사본을 넘겨줍니다. `edit` 을 부른 뒤에만 부릅니다. */
            vector<T>&& take() { return std::move( _listEdit ); }

        private:
            const vector<T>& _listShown;
            vector<T>        _listEdit;
            uint8            _bEditing : 1;
        };
    } // namespace

    /**
     * @class RetargetPanel
     * @brief 리타깃 프로필 편집 창입니다. 파일 머리말 참고.
     */
    class RetargetPanel final : public EditorPreviewPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 120.0f, 47.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        /** @brief 글 칸 오른쪽에 붙는 이름의 너비(96 DPI 픽셀)입니다 — 원본 · 대상 두 칸을 가른다. */
        static constexpr float32 kLabelColumns = 21.0f;
        /** @brief 미리보기 뷰포트 높이(96 DPI 픽셀)입니다. */
        static constexpr EditorPx kPreviewHeight{ 300.0f };
        /** @brief 리타깃 포즈 돌림을 끄는 속도(도 / 픽셀)입니다. */
        static constexpr float32 kPoseDragSpeed = 0.5f;
        /** @brief 리타깃 포즈 돌림의 범위(도)입니다. */
        static constexpr float32 kPoseDegreeLimit = 180.0f;
        /** @brief 본 목록 칸의 안내입니다. */
        static constexpr const utf8* kBoneListHint = "root to end: a, b, c";

        /**
         * @brief 접을 수 있는 구역 머리글입니다(처음에는 열려 있다). 열렸으면 true 입니다. @p pLabel 은 지금 언어의 제목, @p pStableID 는 영어 이름(창 안 ID · 테스트 표지)이다.
         * @details 머리글마다 표식 `retarget.section.<제목>` 을 남긴다 — 구역이 쌓여 창 아래 위젯이 보이는 영역 밖으로 밀리면 시나리오가 위 구역을 눌러 접고 닿게 한다.
         */
        [[nodiscard]] static bool drawSection( const utf8* pLabel, const utf8* pStableID )
        {
            const ScopedEditorTreeNode openHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, EditorThemeUtil::makeStableLabel( pLabel, pStableID ), EditorTreeNodeFlags::DefaultOpen } );
            const bool                 bOpen      = openHeader.isOpen();
            EditorAutomationTags::recordFormat( "retarget.section.%#", pStableID );
            return bOpen;
        }

        /** @brief 리타깃 포즈 돌림 크기의 합(도)을 반올림합니다. */
        [[nodiscard]] static uint32 sumPoseTurnDegrees( const vector<RetargetPoseBone>& listPose )
        {
            float32 sum = 0.0f;
            for ( const RetargetPoseBone& poseBone : listPose )
            {
                const float3 degrees = poseBone._rotation.degrees();
                sum += MathUtil::abs( degrees._x ) + MathUtil::abs( degrees._y ) + MathUtil::abs( degrees._z );
            }
            return MathUtil::roundToInt<uint32>( sum );
        }

        /** @brief 본마다 부모까지 선을 긋습니다(위치는 스켈레톤 순서). */
        static void drawBones( EditorProjectedLineRenderer& renderer, const Skeleton& skeleton, const vector<float3>& listPosition, const float4& color )
        {
            const vector<int32>& listParent = skeleton.getParentIndices();
            for ( size_t boneIndex = 0; boneIndex < listPosition.size() && boneIndex < listParent.size(); ++boneIndex )
            {
                const int32 parent = listParent[boneIndex];
                if ( parent >= 0 && static_cast<size_t>( parent ) < listPosition.size() )
                    renderer.drawLine( listPosition[static_cast<size_t>( parent )], listPosition[boneIndex], color );
            }
        }

    public:
        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "charactereditor.retarget";

        /** @brief 자동화 감시 값이 읽는 값입니다. 패널이 그릴 때마다 게시합니다(게임 스레드). 값은 이 패널 인스턴스의 것이라 에디터마다 따로이고 패널과 함께 사라집니다. */
        struct WatchValues
        {
            uint32 _targetPoseCount{ 0 };     ///< 프로필의 리타깃 포즈 줄 수
            uint32 _previewSegmentCount{ 0 }; ///< 지난 그리기에 미리보기가 그은 선분 수
            uint32 _chainCount{ 0 };          ///< 프로필의 사슬 수
            uint32 _poseTurnDegrees{ 0 };     ///< 프로필의 리타깃 포즈 돌림 크기 합(도, 반올림) — 끌기가 프로필에 들어갔는지 본다
        };

        RetargetPanel();

        const utf8* getPanelTitle() const override { return "Retarget Profile"; }

        const RetargetProfile& getProfile() const { return _model.getProfile(); }
        const WatchValues&     getPublished() const { return _published; }

    protected:
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        bool               canAcceptDocumentPath( string_view assetPath ) const override;
        string             captureDocumentText() const override { return _model.getProfile().toXML(); }
        [[nodiscard]] bool applyDocumentText( string_view text ) override;

        /** @brief 맞춤(F)이 담을 구입니다. 처음 열 때의 카메라와 같은 값입니다. */
        bool tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override { return _preview.tryGetFrameSphere( outCenter, outRadius ); }

    private:
        /** @brief 사슬 한 줄의 편집 글(이름과 쉼표로 나눈 본 이름)입니다. 프로필과 같은 순서입니다. 본이 많은 사슬이 잘리지 않게 길이 제한 없는 글로 둔다. */
        struct ChainText
        {
            string _name{};
            string _source{};
            string _target{};
        };

        ToolAssetLoadResult loadDocument( string_view path ) override;

        void drawNewDocumentRow();
        void drawSkeletonRows();
        void drawPreviewSection();
        void drawRootAndPelvisRows();
        void drawOptionRows();
        void drawChainRows();
        /** @brief 사슬 본 목록 칸 하나입니다. 칸을 떠날 때 목록을 바꾸면 true 이고, 비어 있으면 받지 않고 글을 되돌립니다. */
        [[nodiscard]] bool drawChainBoneField( const utf8* pID, string& inoutText, const vector<hashed_string>& listCurrentBone, vector<hashed_string>& outListBone );
        void               drawTargetPoseRows();
        void               drawBonePairRows();
        void               drawInspection();
        /** @brief 두 스켈레톤을 겹쳐 긋습니다(뷰포트를 그린 직후). */
        void drawSkeletonLines();
        /** @brief 모델 편집 연산 뒤에 상태 줄을 비우고 칸 · 미리보기 · 점검을 다시 맞춥니다(알림은 모델이 이미 냈다). */
        void refreshAfterEdit();
        /** @brief 프로필에서 편집 글(스켈레톤 경로 · 사슬 본 목록)을 다시 채우고 미리보기와 점검을 맞춥니다. 스켈레톤 경로가 그대로면 디스크를 읽지 않고 카메라도 그대로입니다. */
        void syncFromProfile();

    private:
        RetargetProfileEditModel  _model; ///< 편집 중인 프로필과 편집 연산(연산이 알린다 — 감사 E-16)
        RetargetProfileInspection _inspection;
        RetargetPreviewViewModel  _preview;
        vector<ChainText>         _listChainText;
        string                    _inspectionError;
        string                    _status;
        string                    _sourceSkeleton;
        string                    _targetSkeleton;
        string                    _newDocumentPath;
        string                    _arrPairName[4]; ///< 루트 원본 · 루트 대상 · 골반 원본 · 골반 대상(뼈 이름이 곧 키라 길이 상한이 없다)
        string                    _newChainName;
        string                    _newChainSource;
        string                    _newChainTarget;
        string                    _newPairSource;
        string                    _newPairTarget;
        string                    _newPoseBone;
        WatchValues               _published; ///< 감시 값이 읽는 게시 값
    };

    SW_EDITOR_PANEL( RetargetPanel, RetargetPanel::kPanelID, EditorPanelCategory::Custom, Extension );

    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorRetargetPoseCount, "Editor.RetargetPoseCount", "Retarget pose rows (target bone turns) in the profile the Retarget Profile window has open",
                                         RetargetPanel, &RetargetPanel::getPublished, &RetargetPanel::WatchValues::_targetPoseCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorRetargetPreviewSegments, "Editor.RetargetPreviewSegments", "Skeleton line segments the Retarget Profile window's 3D preview drew last frame",
                                         RetargetPanel, &RetargetPanel::getPublished, &RetargetPanel::WatchValues::_previewSegmentCount, Render );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorRetargetChainCount, "Editor.RetargetChainCount", "Chains in the profile the Retarget Profile window has open",
                                         RetargetPanel, &RetargetPanel::getPublished, &RetargetPanel::WatchValues::_chainCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorRetargetPoseTurnDegrees, "Editor.RetargetPoseTurnDegrees", "Sum of the retarget pose turn sizes (degrees, rounded) in the profile the Retarget Profile window has open",
                                         RetargetPanel, &RetargetPanel::getPublished, &RetargetPanel::WatchValues::_poseTurnDegrees, Simulation );

    RetargetPanel::RetargetPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus, kInitialSize }
        , _model{}
        , _inspection{}
        , _preview{}
        , _listChainText{}
        , _inspectionError{}
        , _status{}
        , _sourceSkeleton{}
        , _targetSkeleton{}
        , _newDocumentPath{}
        , _arrPairName{}
        , _newChainName{ "Chain" }
        , _newChainSource{}
        , _newChainTarget{}
        , _newPairSource{}
        , _newPairTarget{}
        , _newPoseBone{}
        , _published{}
    {
        _model.setDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델 연산이 낸다(감사 E-16)
    }

    void RetargetPanel::drawDocumentContent()
    {
        beginPreviewFrame();
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawNewDocumentRow();
        drawDocumentOpenBar( "retarget" );
        _published._targetPoseCount     = static_cast<uint32>( _model.getProfile().getTargetPose().size() );
        _published._chainCount          = static_cast<uint32>( _model.getProfile().getChains().size() );
        _published._poseTurnDegrees     = sumPoseTurnDegrees( _model.getProfile().getTargetPose() );
        _published._previewSegmentCount = 0; // 미리보기를 접거나 스켈레톤을 지운 프레임에 앞 값이 남지 않게 그릴 때만 채운다
        if ( getLoadedAssetPath().empty() )
        {
            drawEmptyState( SW_LOCKEY( "EdPlugin", "OpenARetargetXmlOrTypeANew" ) );
            return;
        }
        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        if ( drawSection( SW_LOCKEY( "EdPluginWidget", "Skeletons" ), "Skeletons" ) )
            drawSkeletonRows();
        if ( drawSection( SW_LOCKEY( "EdPluginWidget", "Preview" ), "Preview" ) )
            drawPreviewSection();
        if ( drawSection( SW_LOCKEY( "EdPluginWidget", "RootAndPelvis" ), "Root and pelvis" ) )
            drawRootAndPelvisRows();
        if ( drawSection( SW_LOCKEY( "EdPluginWidget", "Options" ), "Options" ) )
            drawOptionRows();
        if ( drawSection( SW_LOCKEY( "EdPluginWidget", "Chains" ), "Chains" ) )
            drawChainRows();
        if ( drawSection( SW_LOCKEY( "EdPluginWidget", "RetargetPose" ), "Retarget pose" ) )
            drawTargetPoseRows();
        if ( drawSection( SW_LOCKEY( "EdPluginWidget", "BoneMap" ), "Bone map" ) )
            drawBonePairRows();
        if ( drawSection( SW_LOCKEY( "EdPluginWidget", "Check" ), "Check" ) )
            drawInspection();
        EditorWidgets::drawPanelStatus( _status.c_str() );
    }

    bool RetargetPanel::saveDocument( AssetWriter& writer )
    {
        // 묶이지 않는 프로필은 런타임이 쓸 수 없다 — 저장하지 않는다.
        const expected<void> inspected = RetargetProfileInspection::inspect( _model.getProfile(), _inspection );
        _inspectionError               = inspected.has_value() ? string{} : toString( inspected.error() );
        if ( inspected.has_value() == false )
        {
            _status = SW_LOCKEYFORMAT( "EdPlugin", "RetargetNotSaved", TextArgumentList().addText( "reason", _inspectionError ) );
            return false;
        }
        const optional<DiskPath> writePath = getDocumentDiskPath();                                                               // 읽은 그 자리
        if ( writePath.has_value() == false || writer.saveAsset( *writePath, _model.getProfile() ) != AssetWriteResult::Written ) // 변형(`_base`)은 부모와의 차이로 쓴다
        {
            _status = writePath.has_value() == false ? SW_LOCKEY( "EdPlugin", "StatusNoWritePath" ) : SW_LOCKEY( "EdPlugin", "RetargetWriteFailed" );
            return false;
        }
        SW_LOG_INFO_ID( "RetargetPanel.RetargetProfileSaved", "Retarget profile saved to %#", writePath->c_str() );
        _status = SW_LOCKEY( "EdPlugin", "RetargetSaved" );
        return true;
    }

    bool RetargetPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, RetargetProfile::kAssetType );
    }

    ToolAssetLoadResult RetargetPanel::loadDocument( string_view path )
    {
        const ToolAssetLoadResult result = _model.loadDocument( path );
        if ( result == ToolAssetLoadResult::Malformed )
        {
            _status = SW_LOCKEY( "EdPlugin", "RetargetUnreadable" ); // 열린 프로필 · 칸 · 미리보기는 그대로다
            return result;
        }
        // 문서를 새로 읽으면 스켈레톤 파일도 지금 것을 본다. 칸도 새 프로필에 맞춘다 — 앞 문서의 글이 칸에 남아 있으면 고칠 때 섞인다.
        _preview.reloadSkeletons( _model.getProfile() );
        syncFromProfile();
        _status = result == ToolAssetLoadResult::Missing ? SW_LOCKEY( "EdPlugin", "RetargetNewProfile" ) : SW_LOCKEY( "EdPlugin", "RetargetLoaded" );
        return result;
    }

    bool RetargetPanel::applyDocumentText( string_view text )
    {
        // 모델은 문서를 통째로 바꾸는 `replace` 로만 받는다(편집 연산 밖에서 프로필을 고치는 길이 없다). 그래서 새 프로필에 읽어 넘긴다.
        RetargetProfile restored;
        if ( restored.loadFromDetachedText( text, "retarget undo" ) == false )
        {
            _status = SW_LOCKEY( "EdPlugin", "RetargetUndoStepUnreadable" );
            return false;
        }
        restored.setBaseID( _model.getProfile().getBaseID() ); // 되돌리기 글은 펼친 한 벌이다 — 문서의 부모는 그대로 둬야 저장이 차이로 쓴다
        _model.replace( std::move( restored ) );
        syncFromProfile();
        return true;
    }

    void RetargetPanel::syncFromProfile()
    {
        _sourceSkeleton = string_view( _model.getProfile().getSourceSkeletonPath() );
        _targetSkeleton = string_view( _model.getProfile().getTargetSkeletonPath() );
        _arrPairName[0] = _model.getProfile().getSourceRoot().c_str();
        _arrPairName[1] = _model.getProfile().getTargetRoot().c_str();
        _arrPairName[2] = _model.getProfile().getSourcePelvis().c_str();
        _arrPairName[3] = _model.getProfile().getTargetPelvis().c_str();
        _listChainText.assign( _model.getProfile().getChains().size(), ChainText{} );
        for ( size_t chainIndex = 0; chainIndex < _model.getProfile().getChains().size(); ++chainIndex )
        {
            const RetargetChain& chain         = _model.getProfile().getChains()[chainIndex];
            _listChainText[chainIndex]._name   = chain._name.c_str();
            _listChainText[chainIndex]._source = RetargetProfileEditModel::joinNames( chain._listSourceBone );
            _listChainText[chainIndex]._target = RetargetProfileEditModel::joinNames( chain._listTargetBone );
        }
        if ( _preview.isStale( _model.getProfile() ) )
            _preview.reloadSkeletons( _model.getProfile() );
        else
            _preview.rebuildPoses( _model.getProfile() );
        // 실패는 점검 칸이 보인다
        const expected<void> inspected = RetargetProfileInspection::inspect( _model.getProfile(), _preview.isSourceReady() ? &_preview.getSourceSkeleton() : nullptr, _preview.isTargetReady() ? &_preview.getTargetSkeleton() : nullptr, _inspection );
        _inspectionError               = inspected.has_value() ? string{} : toString( inspected.error() );
    }

    void RetargetPanel::refreshAfterEdit()
    {
        _status.clear(); // "Saved" 같은 앞 결과는 고친 뒤에는 맞지 않다(알림 · 되돌리기 이름은 연산을 한 모델이 냈다)
        syncFromProfile();
    }

    void RetargetPanel::drawNewDocumentRow()
    {
        EditorChrome::setNextItemWidthColumns( kDocumentPathColumns );
        (void)EditorWidgets::drawHintField( "##NewRetargetPath", _newDocumentPath, "<asset id>.retarget.xml", "retarget.newPath" );
        ImGui::SameLine();
        const bool bPathValid = canAcceptDocumentPath( _newDocumentPath );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bPathValid == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "New" ) } ) )
                requestOpenDocument( _newDocumentPath ); // 없는 파일이면 `loadDocument` 가 빈 문서로 연다
        }
        EditorAutomationTags::record( "retarget.new" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "StartAnEmptyProfileAtThisAsset" ) );
    }

    void RetargetPanel::drawSkeletonRows()
    {
        const float32 fieldWidth = -EditorChrome::measureColumns( kLabelColumns );
        EditorWidth::measured( fieldWidth ).applyToNextItem();
        const bool bSourceDone = EditorWidgets::drawAssetPathField( "Source skeleton", _sourceSkeleton, "*.skeleton.xml", ".skeleton.xml", "retarget.sourceSkeleton" )._bDeactivatedAfterEdit;
        EditorWidth::measured( fieldWidth ).applyToNextItem();
        const bool bTargetDone = EditorWidgets::drawAssetPathField( "Target skeleton", _targetSkeleton, "*.skeleton.xml", ".skeleton.xml", "retarget.targetSkeleton" )._bDeactivatedAfterEdit;
        if ( bSourceDone || bTargetDone )
        {
            _model.setSkeletonPaths( _sourceSkeleton.c_str(), _targetSkeleton.c_str() );
            refreshAfterEdit();
        }
    }

    void RetargetPanel::drawPreviewSection()
    {
        if ( _preview.isAnyReady() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "SetTheSourceAndTargetSkeletonsToSee" ) );
            return;
        }
        if ( _preview.consumeFramePending() )
        {
            // 두 스켈레톤이 담기는 구로 카메라를 맞춘다.
            float3  center{};
            float32 radius = 0.0f;
            if ( _preview.tryGetFrameSphere( center, radius ) )
                getPreviewViewport().frameSphere( center, radius );
        }
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Viewport", "BoneSource" ) ), "source" );
        ImGui::SameLine();
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Viewport", "BonePose" ) ),
                            "target (with retarget pose)" );
        ImGui::SameLine();
        ImGui::TextDisabled( "target reference" );
        const float2 available = float2{ ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y };
        drawPreviewViewport( float2{ available._x, kPreviewHeight.toScreen() }, false );
        EditorAutomationTags::record( "retarget.preview" );
        drawSkeletonLines();
    }

    void RetargetPanel::drawSkeletonLines()
    {
        const EditorPreviewViewport& viewport = getPreviewViewport();
        const float2                 position = viewport.getImagePosition();
        const float2                 size     = viewport.getImageSize();
        if ( size._x <= 0.0f || size._y <= 0.0f )
            return;
        float4x4 viewProjection{};
        float3   eye{};
        viewport.computeViewProjection( size._x / size._y, viewProjection, eye );
        EditorProjectedLineRenderer renderer{ ImGui::GetWindowDrawList(), viewProjection, position, size };
        if ( _preview.isSourceReady() )
            drawBones( renderer, _preview.getSourceSkeleton(), _preview.getSourcePositions(), SW_THEME_COLOR( "Viewport", "BoneSource" ).toFloat4() );
        if ( _preview.isTargetReady() )
        {
            // 리타깃 포즈가 있을 때만 레퍼런스를 따로 긋는다 — 없으면 둘이 같아 선이 겹친다.
            if ( _model.getProfile().getTargetPose().empty() == false )
                drawBones( renderer, _preview.getTargetSkeleton(), _preview.getTargetReferencePositions(), SW_THEME_COLOR( "Viewport", "BoneReference" ).toFloat4() );
            drawBones( renderer, _preview.getTargetSkeleton(), _preview.getTargetPosePositions(), SW_THEME_COLOR( "Viewport", "BonePose" ).toFloat4() );
        }
        _published._previewSegmentCount = renderer.getDrawnSegmentCount();
    }

    void RetargetPanel::drawRootAndPelvisRows()
    {
        const utf8* const arrLabel[4] = { "Root (source)", "Root (target)", "Pelvis (source)", "Pelvis (target)" };
        bool              bChanged    = false;
        for ( uint32 index = 0; index < 4; ++index )
        {
            const ScopedEditorID idScope( static_cast<int32>( index ) );
            EditorWidgets::drawInlineLabel( arrLabel[index] ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
            EditorChrome::setNextItemWidthColumns( kNameInputColumns );
            EditorWidgets::inputText( SW_WIDGET_ID( "##bone" ), _arrPairName[index] );
            bChanged = ImGui::IsItemDeactivatedAfterEdit() || bChanged;
            if ( index % 2 == 0 )
                ImGui::SameLine();
        }
        if ( bChanged == false )
            return;
        _model.setRootAndPelvis( hashed_string( _arrPairName[0].c_str() ), hashed_string( _arrPairName[1].c_str() ), hashed_string( _arrPairName[2].c_str() ),
                                 hashed_string( _arrPairName[3].c_str() ) );
        refreshAfterEdit();
    }

    void RetargetPanel::drawOptionRows()
    {
        RetargetTranslationMode mode = _model.getProfile().getTranslationMode();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "Translation" ) );
        EditorChrome::setNextItemWidthColumns( kTranslationModeColumns );
        if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##Translation" ), mode ) )
        {
            _model.setTranslationMode( mode );
            refreshAfterEdit();
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "HowRootAndPelvisMovementIsCarried" ) );
        bool bMapSameNames = _model.getProfile().shouldMapSameNames();
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdPlugin", "MapSameNames" ), &bMapSameNames } ) )
        {
            _model.setMapSameNames( bMapSameNames );
            refreshAfterEdit();
        }
        ImGui::SameLine();
        float32 heightRatio = _model.getProfile().getHeightRatioOverride();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "HeightRatio0Pelvis" ) );
        EditorChrome::setNextItemWidthColumns( kHeightRatioColumns );
        EditorWidgets::dragFloat( SW_WIDGET_ID( "##Heightratio0pelvis" ), &heightRatio, EditorWidgets::kFineDragSpeed, 0.0f, kMaxHeightRatio, "%.3f" );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
        {
            _model.setHeightRatioOverride( heightRatio );
            refreshAfterEdit();
        }
    }

    bool RetargetPanel::drawChainBoneField( const utf8* pID, string& inoutText, const vector<hashed_string>& listCurrentBone, vector<hashed_string>& outListBone )
    {
        (void)EditorWidgets::drawTextField( pID, inoutText, EditorWidth::fill() );
        const bool bCommitted = ImGui::IsItemDeactivatedAfterEdit();
        EditorWidgets::drawTooltip( kBoneListHint );
        if ( bCommitted == false )
            return false;
        vector<hashed_string> listBone = RetargetProfileEditModel::parseNames( inoutText );
        if ( listBone.empty() )
        {
            // 본 목록이 빈 사슬은 다시 읽을 때 오류다 — 되돌리기가 그 글로 돌아오면 프로필이 비어 버린다. 사슬을 지우는 길은 Remove 다.
            _status   = SW_LOCKEY( "EdPlugin", "RetargetChainNeedsBones" );
            inoutText = RetargetProfileEditModel::joinNames( listCurrentBone );
            return false;
        }
        outListBone = std::move( listBone );
        return true;
    }

    void RetargetPanel::drawChainRows()
    {
        const vector<RetargetChain>&    listShown = _model.getProfile().getChains();
        RetargetListEdit<RetargetChain> list{ listShown }; // 모든 사슬의 본 목록을 그리기마다 복사하지 않는다
        uint32                          removeIndex = constant::invalid_index::kUint32;
        bool                            bChanged    = false;
        for ( uint32 chainIndex = 0; chainIndex < static_cast<uint32>( listShown.size() ) && chainIndex < _listChainText.size(); ++chainIndex )
        {
            const RetargetChain& chain = listShown[chainIndex];
            ChainText&           text  = _listChainText[chainIndex];
            const ScopedEditorID idScope( static_cast<int32>( chainIndex ) );
            ImGui::SeparatorText( chain._name.c_str() );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "Name" ) );
            (void)EditorWidgets::drawTextField( "##ChainName", text._name, EditorWidth::fill() );
            if ( ImGui::IsItemDeactivatedAfterEdit() )
            {
                // 빈 이름 · 겹친 이름은 다시 읽을 때 오류다 — 받지 않고 칸을 되돌린다.
                const hashed_string newChainName( string_view( text._name ) );
                if ( RetargetProfileEditModel::renameChain( list.edit(), chainIndex, newChainName ) )
                {
                    bChanged = true;
                }
                else if ( ( chain._name == newChainName ) == false )
                {
                    _status    = SW_LOCKEY( "EdPlugin", "RetargetChainNameInvalid" );
                    text._name = chain._name.c_str();
                }
            }
            vector<hashed_string> listParsedBone;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "SourceBones" ) );
            if ( drawChainBoneField( "##SourceBones", text._source, chain._listSourceBone, listParsedBone ) )
            {
                list.edit()[chainIndex]._listSourceBone = std::move( listParsedBone );
                bChanged                                = true;
            }
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "TargetBones" ) );
            if ( drawChainBoneField( "##TargetBones", text._target, chain._listTargetBone, listParsedBone ) )
            {
                list.edit()[chainIndex]._listTargetBone = std::move( listParsedBone );
                bChanged                                = true;
            }
            bool bIKGoal = chain._bIKGoal;
            if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdPlugin", "IKGoal" ), &bIKGoal } ) )
            {
                list.edit()[chainIndex]._bIKGoal = bIKGoal;
                bChanged                         = true;
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "SolveTheEndOntoTheSourceEnd" ) );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeIndex = chainIndex;
        }
        if ( removeIndex != constant::invalid_index::kUint32 )
        {
            VectorUtil::removeAt( list.edit(), removeIndex );
            bChanged = true;
        }

        ImGui::SeparatorText( SW_LOCKEY( "EdPlugin", "AddChain" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "Name" ) );
        EditorChrome::setNextItemWidthColumns( kNameInputColumns );
        EditorWidgets::inputText( SW_WIDGET_ID( "##NewChain" ), _newChainName );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "SourceBones" ) );
        (void)EditorWidgets::drawTextField( "##NewChainSource", _newChainSource, EditorWidth::fill() );
        EditorWidgets::drawTooltip( kBoneListHint );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "TargetBones" ) );
        (void)EditorWidgets::drawTextField( "##NewChainTarget", _newChainTarget, EditorWidth::fill() );
        EditorWidgets::drawTooltip( kBoneListHint );
        // 빈 본 목록 · 겹친 이름은 다시 읽을 때 오류다 — 다 채워야 더한다.
        optional<RetargetChain> newChain = RetargetProfileEditModel::makeChain( list.view(), _newChainName.c_str(), _newChainSource, _newChainTarget );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( newChain.has_value() == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "AddChain" ) } ) )
            {
                list.edit().push_back( std::move( *newChain ) );
                _newChainSource.clear();
                _newChainTarget.clear();
                bChanged = true;
            }
        }
        EditorAutomationTags::record( "retarget.addChain" );
        if ( bChanged )
        {
            _model.setChains( list.take() );
            refreshAfterEdit();
        }
    }

    void RetargetPanel::drawTargetPoseRows()
    {
        const vector<RetargetPoseBone>&    listShown = _model.getProfile().getTargetPose();
        RetargetListEdit<RetargetPoseBone> list{ listShown };
        uint32                             removeIndex      = constant::invalid_index::kUint32;
        bool                               bChanged         = false;
        bool                               bDragged         = false;
        constexpr float32                  kFieldColumns    = 31.0f; ///< 각도 칸의 글자 칸 수
        constexpr float32                  kBoneNameColumns = 28.0f; ///< 뼈 이름 열의 글자 칸 수
        const float32                      fieldWidth       = EditorChrome::measureColumns( kFieldColumns );
        for ( uint32 poseIndex = 0; poseIndex < static_cast<uint32>( listShown.size() ); ++poseIndex )
        {
            const RetargetPoseBone& poseBone = listShown[poseIndex];
            const ScopedEditorID    idScope( static_cast<int32>( poseIndex ) );
            ImGui::Text( "%s", poseBone._bone.c_str() );
            ImGui::SameLine( EditorChrome::measureColumns( kBoneNameColumns ) );
            const float3 degrees      = poseBone._rotation.degrees();
            float32      arrDegree[3] = { degrees._x, degrees._y, degrees._z };
            EditorWidth::measured( fieldWidth ).applyToNextItem();
            if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Rotation" ), arrDegree, kPoseDragSpeed, -kPoseDegreeLimit, kPoseDegreeLimit, "%.1f" ) )
            {
                list.edit()[poseIndex]._rotation = EulerAngles::fromDegrees( float3{ arrDegree[0], arrDegree[1], arrDegree[2] } );
                bDragged                         = true; // 끄는 동안 미리보기가 바로 바뀐다 — 되돌리기 단계는 놓을 때 한 번
            }
            if ( ImGui::IsItemDeactivatedAfterEdit() )
                bChanged = true;
            EditorAutomationTags::record( "retarget.targetPose.rotation" );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeIndex = poseIndex;
        }
        if ( removeIndex != constant::invalid_index::kUint32 )
        {
            VectorUtil::removeAt( list.edit(), removeIndex );
            bChanged = true;
        }
        EditorChrome::setNextItemWidthColumns( kNameInputColumns );
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##NewPoseBone" ), "target bone", _newPoseBone );
        EditorAutomationTags::record( "retarget.targetPose.newBone" );
        ImGui::SameLine();
        const hashed_string newBone( _newPoseBone.c_str() );
        const bool          bBoneUsable = _preview.hasTargetBone( newBone ) && RetargetProfileEditModel::canAddPoseBone( list.view(), newBone ); // 대상 스켈레톤에 있는 본만 받는다
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bBoneUsable == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "AddBoneTurn" ) } ) )
            {
                list.edit().push_back( RetargetPoseBone{ newBone, EulerAngles{} } );
                bChanged = true;
            }
        }
        EditorAutomationTags::record( "retarget.targetPose.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "TurnATargetBoneInItsParent" ) );
        // 끄는 값도 프로필에 넣는다 — 사본만 고치면 다음 프레임이 프로필에서 다시 복사해 끌기가 사라지고 미리보기도 앞 값을 그린다. 되돌리기 단계는 놓을 때 한 번(기준 글은 끌기 전 그대로다).
        // 끄는 동안의 알림은 상호작용 구간 하나로 묶인다 — 되돌리기 한 단계는 놓을 때다(모델이 알린다)
        if ( bChanged || bDragged )
            _model.setTargetPose( std::move( list.edit() ) ); // 놓은 프레임은 값이 그대로여도 모델이 상호작용 구간을 닫으려 부른다
        if ( bChanged )
            refreshAfterEdit();
        else if ( bDragged )
            _preview.rebuildPoses( _model.getProfile() );
    }

    void RetargetPanel::drawBonePairRows()
    {
        const vector<RetargetBonePair>&    listShown = _model.getProfile().getBonePairs(); // 본 수만큼 길 수 있다
        RetargetListEdit<RetargetBonePair> list{ listShown };
        uint32                             removeIndex = constant::invalid_index::kUint32;
        EditorVirtualList                  virtualList( static_cast<int32>( listShown.size() ) ); // 본 수만큼 긴 납작 목록이다 — 보이는 줄만 그린다
        while ( virtualList.step() )
        {
            for ( int32 pairIndex = virtualList.getBegin(); pairIndex < virtualList.getEnd(); ++pairIndex )
            {
                const RetargetBonePair& pair = listShown[static_cast<size_t>( pairIndex )];
                const ScopedEditorID    idScope( pairIndex );
                ImGui::Text( "%s -> %s", pair._source.c_str(), pair._target.c_str() );
                if ( EditorWidgets::drawInlineButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                    removeIndex = static_cast<uint32>( pairIndex );
            }
        }
        bool bChanged = false;
        if ( removeIndex != constant::invalid_index::kUint32 )
        {
            VectorUtil::removeAt( list.edit(), removeIndex );
            bChanged = true;
        }
        EditorChrome::setNextItemWidthColumns( kPairBoneColumns );
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##PairSource" ), "source bone", _newPairSource );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( kPairBoneColumns );
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##PairTarget" ), "target bone", _newPairTarget );
        ImGui::SameLine();
        const hashed_string newSource( _newPairSource.c_str() );
        const hashed_string newTarget( _newPairTarget.c_str() );
        // 두 스켈레톤에 있는 본만 받는다. 없는 이름을 적어 두면 프로필이 묶이지 않아 저장되지 않는다.
        const bool bPairUsable = _preview.hasSourceBone( newSource ) && _preview.hasTargetBone( newTarget ) && RetargetProfileEditModel::canAddBonePair( list.view(), newSource, newTarget );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bPairUsable == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "AddPair" ) } ) )
            {
                list.edit().push_back( RetargetBonePair{ newSource, newTarget } );
                bChanged = true;
            }
        }
        EditorAutomationTags::record( "retarget.addPair" );
        if ( bChanged )
        {
            _model.setBonePairs( list.take() );
            refreshAfterEdit();
        }
    }

    void RetargetPanel::drawInspection()
    {
        if ( _inspectionError.empty() == false )
        {
            {
                const ScopedEditorStyle textColor{
                    { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Warning" ) }
                };
                if ( _inspection._listProblem.empty() )
                    ImGui::TextWrapped( "%s", _inspectionError.c_str() );
                for ( const string& problem : _inspection._listProblem )
                {
                    ImGui::TextWrapped( "%s", problem.c_str() );
                }
            }
            return;
        }
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "BindsOfTargetBones", TextArgumentList().addInteger( "mappedTargetBoneCount", static_cast<int64>( _inspection._mappedTargetBoneCount ) ).addInteger( "targetBoneCount", static_cast<int64>( _inspection._targetBoneCount ) ).addDecimal( "heightRatio", static_cast<float64>( _inspection._heightRatio ), 3 ) ).c_str() );
        for ( const RetargetChainInspection& chain : _inspection._listChain )
        {
            const float32 ratio = chain.computeLengthRatio();
            ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "SourceMTargetM", TextArgumentList().addText( "name", chain._name.c_str() ).addDecimal( "sourceLength", static_cast<float64>( chain._sourceLength ), 3 ).addDecimal( "targetLength", static_cast<float64>( chain._targetLength ), 3 ).addDecimal( "ratio", static_cast<float64>( ratio ), 2 ) ).c_str() );
        }
        EditorAutomationTags::record( "retarget.check" );
        const ScopedEditorStyle textColor{
            { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Warning" ) }
        };
        for ( const string& warning : _inspection._listWarning )
        {
            ImGui::TextWrapped( "%s", warning.c_str() );
        }
    }
} // namespace sw::editor
