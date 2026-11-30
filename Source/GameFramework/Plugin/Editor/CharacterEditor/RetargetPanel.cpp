#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorDisplayNameUtil.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/SelfTest/EditorSelfTestInput.h"
#include "Editor/Viewport/EditorProjectedLineRenderer.h"

#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include "GameFramework/Plugin/Editor/CharacterEditor/Model/RetargetPreviewViewModel.h"
#include "GameFramework/Plugin/Editor/CharacterEditor/Model/RetargetProfileEdit.h"
#include "GameFramework/Plugin/Editor/CharacterEditor/Model/RetargetProfileEditModel.h"
#include "GameFramework/Plugin/Editor/CharacterEditor/Model/RetargetProfileInspection.h"

#include <imgui.h>

namespace sw::editor
{
    class EditorProjectedLineRenderer;

    /**
     * @class RetargetPanel
     * @brief 리타깃 프로필 편집 창입니다. 파일 머리말 참고.
     */
    class RetargetPanel final : public EditorPreviewPanel
    {
    public:
        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "charactereditor.retarget";
        /** @brief 처음 패널 크기를 정하는 글 칸 수입니다(폭 · 높이). */
        static constexpr float32 kInitialTextWidth  = 120.0f;
        static constexpr float32 kInitialTextHeight = 47.0f;

        /** @brief 자동화 감시 값이 읽는 값입니다. 패널이 그릴 때마다 게시합니다(게임 스레드). 값은 이 패널 인스턴스의 것이라 에디터마다 따로이고 패널과 함께 사라집니다. */
        struct Published
        {
            uint32 _targetPoseCount{ 0 };     ///< 프로필의 리타깃 포즈 줄 수
            uint32 _previewSegmentCount{ 0 }; ///< 지난 그리기에 미리보기가 그은 선분 수
            uint32 _chainCount{ 0 };          ///< 프로필의 사슬 수
            uint32 _poseTurnDegrees{ 0 };     ///< 프로필의 리타깃 포즈 돌림 크기 합(도, 반올림) — 끌기가 프로필에 들어갔는지 본다
        };

        RetargetPanel();

        const utf8*        getPanelTitle() const override { return "Retarget Profile"; }
        EditorTextExtent   getInitialPanelSize() const override { return EditorTextExtent::ofText( kInitialTextWidth, kInitialTextHeight ); }
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        const RetargetProfile&           getProfile() const { return _model.getProfile(); }
        const RetargetProfileInspection& getInspection() const { return _inspection; }
        /** @brief 지난 점검이 실패한 까닭입니다. 묶였으면 비어 있습니다. */
        const string&    getInspectionError() const { return _inspectionError; }
        const Published& getPublished() const { return _published; }

    private:
        /** @brief 사슬 한 줄의 편집 글(이름과 쉼표로 나눈 본 이름)입니다. 프로필과 같은 순서입니다. 본이 많은 사슬이 잘리지 않게 길이 제한 없는 글로 둔다. */
        struct ChainText
        {
            string _name{};
            string _source{};
            string _target{};
        };

        bool                canAcceptDocumentPath( string_view assetPath ) const override;
        ToolAssetLoadResult loadDocument() override;
        string              captureDocumentText() const override { return _model.getProfile().toXML(); }
        void                applyDocumentText( string_view text ) override;
        /** @brief 맞춤(F)이 담을 구입니다. 처음 열 때의 카메라와 같은 값입니다. */
        bool findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override { return _preview.findFrameSphere( outCenter, outRadius ); }

        void drawNewDocumentRow();
        void drawSkeletonRows();
        void drawPreviewSection();
        void drawRootAndPelvisRows();
        void drawOptionRows();
        void drawChainRows();
        /** @brief 사슬 본 목록 칸 하나입니다. 칸을 떠날 때 목록을 바꾸면 true 이고, 비어 있으면 받지 않고 글을 되돌립니다. */
        [[nodiscard]] bool drawChainBoneField( const utf8* pID, string& inoutText, vector<hashed_string>& inoutListBone );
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
        RetargetProfileEditModel                   _model; ///< 편집 중인 프로필과 편집 연산(연산이 알린다 — 감사 E-16)
        RetargetProfileInspection                  _inspection;
        RetargetPreviewViewModel                   _preview;
        vector<ChainText>                          _listChainText;
        string                                     _inspectionError;
        string                                     _status;
        fixed_string<constant::file::kMaxPathSize> _sourceSkeleton;
        fixed_string<constant::file::kMaxPathSize> _targetSkeleton;
        fixed_string<constant::file::kMaxPathSize> _newDocumentPath;
        fixed_string<constant::buffer::kMax64>     _arrPairName[4]; ///< 루트 원본 · 루트 대상 · 골반 원본 · 골반 대상
        fixed_string<constant::buffer::kMax64>     _newChainName;
        string                                     _newChainSource;
        string                                     _newChainTarget;
        fixed_string<constant::buffer::kMax64>     _newPairSource;
        fixed_string<constant::buffer::kMax64>     _newPairTarget;
        fixed_string<constant::buffer::kMax64>     _newPoseBone;
        Published                                  _published; ///< 감시 값이 읽는 게시 값
    };

    namespace
    {
        struct RetargetPanelInternal
        {
            /** @brief `RetargetTranslationMode` 순서의 표기입니다(파일 표기와 같다). */
            static constexpr const utf8* kArrTranslationMode[] = { "ScaleByPelvisHeight", "Copy", "None" };
            /** @brief 글 칸 오른쪽에 붙는 이름의 너비(96 DPI 픽셀)입니다 — 원본 · 대상 두 칸을 가른다. */
            static constexpr float32 kLabelWidth = 150.0f;
            /** @brief 미리보기 뷰포트 높이(96 DPI 픽셀)입니다. */
            static constexpr float32 kPreviewHeight = 300.0f;
            /** @brief 리타깃 포즈 돌림을 끄는 속도(도 / 픽셀)입니다. */
            static constexpr float32 kPoseDragSpeed = 0.5f;
            /** @brief 리타깃 포즈 돌림의 범위(도)입니다. */
            static constexpr float32 kPoseDegreeLimit = 180.0f;
            /** @brief 본 목록 칸의 안내입니다. */
            static constexpr const utf8* kBoneListHint = "root to end: a, b, c";

            /** @brief 감시 값이 읽는 값 하나입니다 — 패널 인스턴스가 게시한 값 중 @p pField 를 @p outValue 에 씁니다. 패널이 없으면 false 입니다. */
            [[nodiscard]] static bool readPublished( uint32 RetargetPanel::Published::* pField, float64& outValue )
            {
                const EditorPanelRegistrySubsystem* pManager = EditorPanelRegistrySubsystem::findInEditorScope();
                const RetargetPanel*                pPanel   = pManager != nullptr ? pManager->findPanel<RetargetPanel>() : nullptr;
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getPublished().*pField );
                return true;
            }

            /**
             * @brief 접을 수 있는 구역 머리글입니다(처음에는 열려 있다). 열렸으면 true 입니다. @p pLabel 은 지금 언어의 제목, @p pStableID 는 영어 이름(창 안 ID · 테스트 표지)이다.
             * @details 머리글마다 표식 `retarget.section.<제목>` 을 남긴다 — 구역이 쌓여 창 아래 위젯이 보이는 영역 밖으로 밀리면 시나리오가 위 구역을 눌러 접고 닿게 한다.
             */
            [[nodiscard]] static bool drawSection( const utf8* pLabel, const utf8* pStableID )
            {
                const EditorTreeNodeScope openHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, EditorThemeUtil::makeStableLabel( pLabel, pStableID ), EditorTreeNodeFlags::DefaultOpen } );
                const bool                bOpen      = openHeader.isOpen();
                if ( EditorSelfTestMarks::isEnabled() )
                    EditorSelfTestMarks::recordFormat( "retarget.section.%#", pStableID );
                return bOpen;
            }

            [[nodiscard]] static bool readTargetPoseCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readPublished( &RetargetPanel::Published::_targetPoseCount, outValue );
            }
            [[nodiscard]] static bool readPreviewSegmentCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readPublished( &RetargetPanel::Published::_previewSegmentCount, outValue );
            }
            [[nodiscard]] static bool readChainCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readPublished( &RetargetPanel::Published::_chainCount, outValue );
            }
            [[nodiscard]] static bool readPoseTurnDegrees( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readPublished( &RetargetPanel::Published::_poseTurnDegrees, outValue );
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
                return static_cast<uint32>( MathUtil::round( sum ) );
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
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( RetargetPanel, RetargetPanel::kPanelID, EditorPanelCategory::Custom, 9040 );

    SW_AUTOMATION_WATCH( editorRetargetPoseCount, "Editor.RetargetPoseCount", "Retarget pose rows (target bone turns) in the profile the Retarget Profile window has open",
                         &RetargetPanelInternal::readTargetPoseCount, Simulation );
    SW_AUTOMATION_WATCH( editorRetargetPreviewSegments, "Editor.RetargetPreviewSegments", "Skeleton line segments the Retarget Profile window's 3D preview drew last frame",
                         &RetargetPanelInternal::readPreviewSegmentCount, Render );
    SW_AUTOMATION_WATCH( editorRetargetChainCount, "Editor.RetargetChainCount", "Chains in the profile the Retarget Profile window has open", &RetargetPanelInternal::readChainCount, Simulation );
    SW_AUTOMATION_WATCH( editorRetargetPoseTurnDegrees, "Editor.RetargetPoseTurnDegrees", "Sum of the retarget pose turn sizes (degrees, rounded) in the profile the Retarget Profile window has open",
                         &RetargetPanelInternal::readPoseTurnDegrees, Simulation );

    RetargetPanel::RetargetPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, false }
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
        _model.bindDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델 연산이 낸다(감사 E-16)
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
        _published._poseTurnDegrees     = RetargetPanelInternal::sumPoseTurnDegrees( _model.getProfile().getTargetPose() );
        _published._previewSegmentCount = 0; // 미리보기를 접거나 스켈레톤을 지운 프레임에 앞 값이 남지 않게 그릴 때만 채운다
        if ( getLoadedAssetPath().empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "OpenARetargetXmlOrTypeANew" ) );
            return;
        }
        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        using Internal = RetargetPanelInternal;
        if ( Internal::drawSection( SW_LOCKEY( "EdPluginWidget", "Skeletons" ), "Skeletons" ) )
            drawSkeletonRows();
        if ( Internal::drawSection( SW_LOCKEY( "EdPluginWidget", "Preview" ), "Preview" ) )
            drawPreviewSection();
        if ( Internal::drawSection( SW_LOCKEY( "EdPluginWidget", "RootAndPelvis" ), "Root and pelvis" ) )
            drawRootAndPelvisRows();
        if ( Internal::drawSection( SW_LOCKEY( "EdPluginWidget", "Options" ), "Options" ) )
            drawOptionRows();
        if ( Internal::drawSection( SW_LOCKEY( "EdPluginWidget", "Chains" ), "Chains" ) )
            drawChainRows();
        if ( Internal::drawSection( SW_LOCKEY( "EdPluginWidget", "RetargetPose" ), "Retarget pose" ) )
            drawTargetPoseRows();
        if ( Internal::drawSection( SW_LOCKEY( "EdPluginWidget", "BoneMap" ), "Bone map" ) )
            drawBonePairRows();
        if ( Internal::drawSection( SW_LOCKEY( "EdPluginWidget", "Check" ), "Check" ) )
            drawInspection();
        EditorWidgets::drawPanelStatus( _status.c_str() );
    }

    bool RetargetPanel::saveDocument( AssetWriter& writer )
    {
        // 묶이지 않는 프로필은 런타임이 쓸 수 없다 — 저장하지 않는다.
        const expected<void> inspected = RetargetProfileInspection::inspect( _model.getProfile(), _inspection );
        _inspectionError               = inspected.has_value() ? string{} : EditorDisplayNameUtil::makeStatusText( inspected.error() );
        if ( inspected.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> status;
            status.appendFormat( "Not saved: %#", _inspectionError );
            _status = string( status.view() );
            return false;
        }
        const auto writePath = getDocumentDiskPath();                                                                             // 읽은 그 자리
        if ( writePath.has_value() == false || writer.saveAsset( *writePath, _model.getProfile() ) != AssetWriteResult::Written ) // 변형(`_base`)은 부모와의 차이로 쓴다
        {
            _status = writePath.has_value() == false ? string( "No write path for this asset" ) : string( "The profile could not be written (see the log)" );
            return false;
        }
        SW_LOG_INFO_ID( "RetargetPanel.RetargetProfileSaved", "Retarget profile saved to %#", writePath->c_str() );
        _status = "Saved";
        return true;
    }

    bool RetargetPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return StringUtil::endsWith( assetPath, RetargetProfile::kExtension );
    }

    ToolAssetLoadResult RetargetPanel::loadDocument()
    {
        const string path = acceptDocumentToLoad();
        if ( path.empty() )
            return ToolAssetLoadResult::Missing;
        if ( AssetIO::hasAsset( AssetID{ path } ) == false )
        {
            // 없는 경로는 새 프로필이다 — 빈 문서로 시작하고 저장하면 파일을 만든다(스켈레톤 · 뿌리와 골반이 묶이기 전에는 저장되지 않는다).
            _model.replace( RetargetProfile{} );
            syncFromProfile();
            _status = "New profile - set both skeletons and the root and pelvis pairs, then save";
            return ToolAssetLoadResult::Missing;
        }
        // 파일은 런타임과 같은 공유 캐시의 한 벌로 읽고 창은 그 사본을 고친다(저장하면 핫 리로드가 한 벌을 제자리에서 다시 읽는다). 못 읽으면 빈 문서다.
        const shared_ptr<const RetargetProfile> pLoaded = SharedAssetCache<RetargetProfile>::acquire( path ).snapshot();
        const bool                              bLoaded = pLoaded != nullptr;
        _model.replace( bLoaded ? *pLoaded : RetargetProfile{} );
        // 문서를 새로 읽으면 스켈레톤 파일도 지금 것을 본다. 못 읽어도 비워진 프로필에 맞춘다 — 앞 문서의 글이 칸에 남아 있으면 고칠 때 섞인다.
        _preview.reloadSkeletons( _model.getProfile() );
        syncFromProfile();
        if ( bLoaded == false )
        {
            _status = "The retarget profile could not be read - see the log";
            return ToolAssetLoadResult::Malformed;
        }
        _status = "Loaded";
        return ToolAssetLoadResult::Loaded;
    }

    void RetargetPanel::applyDocumentText( string_view text )
    {
        // 모델은 문서를 통째로 바꾸는 `replace` 로만 받는다(편집 연산 밖에서 프로필을 고치는 길이 없다). 그래서 새 프로필에 읽어 넘긴다.
        RetargetProfile restored;
        if ( restored.loadFromDetachedText( text, "retarget undo" ) == false )
        {
            _status = "This undo step could not be read - see the log";
            return;
        }
        restored.setBaseID( _model.getProfile().getBaseID() ); // 되돌리기 글은 펼친 한 벌이다 — 문서의 부모는 그대로 둬야 저장이 차이로 쓴다
        _model.replace( std::move( restored ) );
        syncFromProfile();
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
            _listChainText[chainIndex]._source = RetargetProfileEdit::joinNames( chain._listSourceBone );
            _listChainText[chainIndex]._target = RetargetProfileEdit::joinNames( chain._listTargetBone );
        }
        if ( _preview.isStale( _model.getProfile() ) )
            _preview.reloadSkeletons( _model.getProfile() );
        else
            _preview.rebuildPoses( _model.getProfile() );
        // 실패는 점검 칸이 보인다
        const expected<void> inspected = RetargetProfileInspection::inspect( _model.getProfile(), _preview.isSourceReady() ? &_preview.getSourceSkeleton() : nullptr, _preview.isTargetReady() ? &_preview.getTargetSkeleton() : nullptr, _inspection );
        _inspectionError               = inspected.has_value() ? string{} : EditorDisplayNameUtil::makeStatusText( inspected.error() );
    }

    void RetargetPanel::refreshAfterEdit()
    {
        _status.clear(); // "Saved" 같은 앞 결과는 고친 뒤에는 맞지 않다(알림 · 되돌리기 이름은 연산을 한 모델이 냈다)
        syncFromProfile();
    }

    void RetargetPanel::drawNewDocumentRow()
    {
        EditorChrome::setNextItemWidthColumns( 48.0f );
        (void)EditorWidgets::drawHintField( "##NewRetargetPath", _newDocumentPath.data(), _newDocumentPath.max_size(), "<asset id>.retarget.xml", "retarget.newPath" );
        ImGui::SameLine();
        const bool bPathValid = canAcceptDocumentPath( string_view( _newDocumentPath.c_str() ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bPathValid == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "New" ) } ) )
                requestOpenDocument( string_view( _newDocumentPath.c_str() ) ); // 없는 파일이면 `loadDocument` 가 빈 문서로 연다
        }
        EditorSelfTestMarks::record( "retarget.new" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "StartAnEmptyProfileAtThisAsset" ) );
    }

    void RetargetPanel::drawSkeletonRows()
    {
        const float32 fieldWidth = -RetargetPanelInternal::kLabelWidth * EditorThemeUtil::getDPIScale();
        ImGui::SetNextItemWidth( fieldWidth );
        const bool bSourceDone = EditorWidgets::drawAssetPathField( "Source skeleton", _sourceSkeleton.data(), _sourceSkeleton.max_size(), "*.skeleton.xml", ".skeleton.xml", "retarget.sourceSkeleton" )._bDeactivatedAfterEdit;
        ImGui::SetNextItemWidth( fieldWidth );
        const bool bTargetDone = EditorWidgets::drawAssetPathField( "Target skeleton", _targetSkeleton.data(), _targetSkeleton.max_size(), "*.skeleton.xml", ".skeleton.xml", "retarget.targetSkeleton" )._bDeactivatedAfterEdit;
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
            if ( _preview.findFrameSphere( center, radius ) )
                getPreviewViewport().frameSphere( center, radius );
        }
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Viewport", "BoneSource" ) ), "source" );
        ImGui::SameLine();
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Viewport", "BonePose" ) ),
                            "target (with retarget pose)" );
        ImGui::SameLine();
        ImGui::TextDisabled( "target reference" );
        const float2 available = float2{ ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y };
        drawPreviewViewport( float2{ available._x, RetargetPanelInternal::kPreviewHeight * EditorThemeUtil::getDPIScale() }, false );
        EditorSelfTestMarks::record( "retarget.preview" );
        drawSkeletonLines();
    }

    void RetargetPanel::drawSkeletonLines()
    {
        using Internal                        = RetargetPanelInternal;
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
            Internal::drawBones( renderer, _preview.getSourceSkeleton(), _preview.getSourcePositions(), SW_THEME_COLOR( "Viewport", "BoneSource" ).toFloat4() );
        if ( _preview.isTargetReady() )
        {
            // 리타깃 포즈가 있을 때만 레퍼런스를 따로 긋는다 — 없으면 둘이 같아 선이 겹친다.
            if ( _model.getProfile().getTargetPose().empty() == false )
                Internal::drawBones( renderer, _preview.getTargetSkeleton(), _preview.getTargetReferencePositions(), SW_THEME_COLOR( "Viewport", "BoneReference" ).toFloat4() );
            Internal::drawBones( renderer, _preview.getTargetSkeleton(), _preview.getTargetPosePositions(), SW_THEME_COLOR( "Viewport", "BonePose" ).toFloat4() );
        }
        _published._previewSegmentCount = renderer.getDrawnSegmentCount();
    }

    void RetargetPanel::drawRootAndPelvisRows()
    {
        const utf8* const arrLabel[4] = { "Root (source)", "Root (target)", "Pelvis (source)", "Pelvis (target)" };
        bool              bChanged    = false;
        for ( uint32 index = 0; index < 4; ++index )
        {
            const EditorIDScope idScope( static_cast<int32>( index ) );
            EditorWidgets::drawInlineLabel( arrLabel[index] ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
            EditorChrome::setNextItemWidthColumns( 21.0f );
            EditorWidgets::inputText( SW_WIDGET_ID( "##bone" ), _arrPairName[index].data(), _arrPairName[index].max_size() );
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
        int32 mode = static_cast<int32>( _model.getProfile().getTranslationMode() );
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "Translation" ) );
        EditorChrome::setNextItemWidthColumns( 27.0f );
        if ( EditorWidgets::combo( SW_WIDGET_ID( "##Translation" ), &mode, RetargetPanelInternal::kArrTranslationMode, static_cast<int32>( SW_COUNT_OF( RetargetPanelInternal::kArrTranslationMode ) ) ) )
        {
            _model.setTranslationMode( static_cast<RetargetTranslationMode>( mode ) );
            refreshAfterEdit();
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "HowRootAndPelvisMovementIsCarried" ) );
        bool bMapSameNames = _model.getProfile().isMappingSameNames();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdPlugin", "MapSameNames" ), &bMapSameNames } ) )
        {
            _model.setMapSameNames( bMapSameNames );
            refreshAfterEdit();
        }
        ImGui::SameLine();
        float32 heightRatio = _model.getProfile().getHeightRatioOverride();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "HeightRatio0Pelvis" ) );
        EditorChrome::setNextItemWidthColumns( 16.0f );
        EditorWidgets::dragFloat( SW_WIDGET_ID( "##Heightratio0pelvis" ), &heightRatio, 0.01f, 0.0f, 10.0f, "%.3f" );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
        {
            _model.setHeightRatioOverride( heightRatio );
            refreshAfterEdit();
        }
    }

    bool RetargetPanel::drawChainBoneField( const utf8* pID, string& inoutText, vector<hashed_string>& inoutListBone )
    {
        (void)EditorWidgets::drawTextField( pID, inoutText, -1.0f );
        const bool bCommitted = ImGui::IsItemDeactivatedAfterEdit();
        EditorWidgets::drawTooltip( RetargetPanelInternal::kBoneListHint );
        if ( bCommitted == false )
            return false;
        vector<hashed_string> listBone = RetargetProfileEdit::parseNames( inoutText );
        if ( listBone.empty() )
        {
            // 본 목록이 빈 사슬은 다시 읽을 때 오류다 — 되돌리기가 그 글로 돌아오면 프로필이 비어 버린다. 사슬을 지우는 길은 Remove 다.
            _status   = "A chain needs at least one bone on each side - use Remove to delete it";
            inoutText = RetargetProfileEdit::joinNames( inoutListBone );
            return false;
        }
        inoutListBone = std::move( listBone );
        return true;
    }

    void RetargetPanel::drawChainRows()
    {
        vector<RetargetChain> listChain   = _model.getProfile().getChains(); // 사본을 고쳐 바뀌었을 때 넣는다
        uint32                removeIndex = constant::invalid_index::kUint32;
        bool                  bChanged    = false;
        for ( uint32 chainIndex = 0; chainIndex < static_cast<uint32>( listChain.size() ) && chainIndex < _listChainText.size(); ++chainIndex )
        {
            RetargetChain&      chain = listChain[chainIndex];
            ChainText&          text  = _listChainText[chainIndex];
            const EditorIDScope idScope( static_cast<int32>( chainIndex ) );
            ImGui::SeparatorText( chain._name.c_str() );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "Name" ) );
            (void)EditorWidgets::drawTextField( "##ChainName", text._name, -1.0f );
            if ( ImGui::IsItemDeactivatedAfterEdit() )
            {
                // 빈 이름 · 겹친 이름은 다시 읽을 때 오류다 — 받지 않고 칸을 되돌린다.
                const hashed_string newChainName( string_view( text._name ) );
                if ( RetargetProfileEdit::renameChain( listChain, chainIndex, newChainName ) )
                {
                    bChanged = true;
                }
                else if ( ( chain._name == newChainName ) == false )
                {
                    _status    = "A chain name must be new and not empty";
                    text._name = chain._name.c_str();
                }
            }
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "SourceBones" ) );
            bChanged = drawChainBoneField( "##SourceBones", text._source, chain._listSourceBone ) || bChanged;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "TargetBones" ) );
            bChanged     = drawChainBoneField( "##TargetBones", text._target, chain._listTargetBone ) || bChanged;
            bool bIKGoal = chain._bIKGoal == SW_TRUE;
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdPlugin", "IKGoal" ), &bIKGoal } ) )
            {
                chain._bIKGoal = bIKGoal ? SW_TRUE : SW_FALSE;
                bChanged       = true;
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "SolveTheEndOntoTheSourceEnd" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "Remove" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeIndex = chainIndex;
        }
        if ( removeIndex != constant::invalid_index::kUint32 )
        {
            listChain.erase( listChain.begin() + removeIndex );
            bChanged = true;
        }

        ImGui::SeparatorText( SW_LOCKEY( "EdPlugin", "AddChain" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "Name" ) );
        EditorChrome::setNextItemWidthColumns( 21.0f );
        EditorWidgets::inputText( SW_WIDGET_ID( "##NewChain" ), _newChainName.data(), _newChainName.max_size() );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "SourceBones" ) );
        (void)EditorWidgets::drawTextField( "##NewChainSource", _newChainSource, -1.0f );
        EditorWidgets::drawTooltip( RetargetPanelInternal::kBoneListHint );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "TargetBones" ) );
        (void)EditorWidgets::drawTextField( "##NewChainTarget", _newChainTarget, -1.0f );
        EditorWidgets::drawTooltip( RetargetPanelInternal::kBoneListHint );
        RetargetChain newChain{};
        // 빈 본 목록 · 겹친 이름은 다시 읽을 때 오류다 — 다 채워야 더한다.
        const bool bNewChainValid = RetargetProfileEdit::makeChain( listChain, _newChainName.c_str(), _newChainSource, _newChainTarget, newChain );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bNewChainValid == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "AddChain" ) } ) )
            {
                listChain.push_back( std::move( newChain ) );
                _newChainSource.clear();
                _newChainTarget.clear();
                bChanged = true;
            }
        }
        EditorSelfTestMarks::record( "retarget.addChain" );
        if ( bChanged )
        {
            _model.setChains( std::move( listChain ) );
            refreshAfterEdit();
        }
    }

    void RetargetPanel::drawTargetPoseRows()
    {
        using Internal                       = RetargetPanelInternal;
        vector<RetargetPoseBone> listPose    = _model.getProfile().getTargetPose(); // 사본을 고쳐 바뀌었을 때 넣는다
        uint32                   removeIndex = constant::invalid_index::kUint32;
        bool                     bChanged    = false;
        bool                     bDragged    = false;
        const float32            fieldWidth  = 220.0f * EditorThemeUtil::getDPIScale();
        for ( uint32 poseIndex = 0; poseIndex < static_cast<uint32>( listPose.size() ); ++poseIndex )
        {
            RetargetPoseBone&   poseBone = listPose[poseIndex];
            const EditorIDScope idScope( static_cast<int32>( poseIndex ) );
            ImGui::Text( "%s", poseBone._bone.c_str() );
            ImGui::SameLine( 200.0f * EditorThemeUtil::getDPIScale() );
            const float3 degrees      = poseBone._rotation.degrees();
            float32      arrDegree[3] = { degrees._x, degrees._y, degrees._z };
            ImGui::SetNextItemWidth( fieldWidth );
            if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Rotation" ), arrDegree, Internal::kPoseDragSpeed, -Internal::kPoseDegreeLimit, Internal::kPoseDegreeLimit, "%.1f" ) )
            {
                poseBone._rotation = EulerAngles::fromDegrees( float3{ arrDegree[0], arrDegree[1], arrDegree[2] } );
                bDragged           = true; // 끄는 동안 미리보기가 바로 바뀐다 — 되돌리기 단계는 놓을 때 한 번
            }
            if ( ImGui::IsItemDeactivatedAfterEdit() )
                bChanged = true;
            EditorSelfTestMarks::record( "retarget.targetPose.rotation" );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "Remove" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeIndex = poseIndex;
        }
        if ( removeIndex != constant::invalid_index::kUint32 )
        {
            listPose.erase( listPose.begin() + removeIndex );
            bChanged = true;
        }
        EditorChrome::setNextItemWidthColumns( 21.0f );
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##NewPoseBone" ), "target bone", _newPoseBone.data(), _newPoseBone.max_size() );
        EditorSelfTestMarks::record( "retarget.targetPose.newBone" );
        ImGui::SameLine();
        const hashed_string newBone( _newPoseBone.c_str() );
        const bool          bBoneUsable = _preview.hasTargetBone( newBone ) && RetargetProfileEdit::canAddPoseBone( listPose, newBone ); // 대상 스켈레톤에 있는 본만 받는다
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bBoneUsable == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "AddBoneTurn" ) } ) )
            {
                listPose.push_back( RetargetPoseBone{ newBone, EulerAngles{} } );
                bChanged = true;
            }
        }
        EditorSelfTestMarks::record( "retarget.targetPose.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "TurnATargetBoneInItsParent" ) );
        // 끄는 값도 프로필에 넣는다 — 사본만 고치면 다음 프레임이 프로필에서 다시 복사해 끌기가 사라지고 미리보기도 앞 값을 그린다. 되돌리기 단계는 놓을 때 한 번(기준 글은 끌기 전 그대로다).
        // 끄는 동안의 알림은 상호작용 구간 하나로 묶인다 — 되돌리기 한 단계는 놓을 때다(모델이 알린다)
        if ( bChanged || bDragged )
            _model.setTargetPose( std::move( listPose ) );
        if ( bChanged )
            refreshAfterEdit();
        else if ( bDragged )
            _preview.rebuildPoses( _model.getProfile() );
    }

    void RetargetPanel::drawBonePairRows()
    {
        vector<RetargetBonePair> listPair    = _model.getProfile().getBonePairs(); // 사본을 고쳐 바뀌었을 때 넣는다
        uint32                   removeIndex = constant::invalid_index::kUint32;
        for ( uint32 pairIndex = 0; pairIndex < static_cast<uint32>( listPair.size() ); ++pairIndex )
        {
            const EditorIDScope idScope( static_cast<int32>( pairIndex ) );
            ImGui::Text( "%s -> %s", listPair[pairIndex]._source.c_str(), listPair[pairIndex]._target.c_str() );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "Remove" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeIndex = pairIndex;
        }
        bool bChanged = false;
        if ( removeIndex != constant::invalid_index::kUint32 )
        {
            listPair.erase( listPair.begin() + removeIndex );
            bChanged = true;
        }
        EditorChrome::setNextItemWidthColumns( 19.0f );
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##PairSource" ), "source bone", _newPairSource.data(), _newPairSource.max_size() );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( 19.0f );
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##PairTarget" ), "target bone", _newPairTarget.data(), _newPairTarget.max_size() );
        ImGui::SameLine();
        const hashed_string newSource( _newPairSource.c_str() );
        const hashed_string newTarget( _newPairTarget.c_str() );
        // 두 스켈레톤에 있는 본만 받는다. 없는 이름을 적어 두면 프로필이 묶이지 않아 저장되지 않는다.
        const bool bPairUsable = _preview.hasSourceBone( newSource ) && _preview.hasTargetBone( newTarget ) && RetargetProfileEdit::canAddBonePair( listPair, newSource, newTarget );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bPairUsable == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "AddPair" ) } ) )
            {
                listPair.push_back( RetargetBonePair{ newSource, newTarget } );
                bChanged = true;
            }
        }
        EditorSelfTestMarks::record( "retarget.addPair" );
        if ( bChanged )
        {
            _model.setBonePairs( std::move( listPair ) );
            refreshAfterEdit();
        }
    }

    void RetargetPanel::drawInspection()
    {
        if ( _inspectionError.empty() == false )
        {
            {
                const EditorStyleScope textColor{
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
        EditorSelfTestMarks::record( "retarget.check" );
        const EditorStyleScope textColor{
            { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Warning" ) }
        };
        for ( const string& warning : _inspection._listWarning )
        {
            ImGui::TextWrapped( "%s", warning.c_str() );
        }
    }
} // namespace sw::editor
