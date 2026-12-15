/**
 * @file CollisionResponsePanel.cpp
 * @brief 충돌 응답 창(물리 설정 `physicssettings.xml`)입니다 — 프로필 × 채널 응답 격자를 보고 칸을 눌러 막음 · 겹침 · 무시를 돌리며, 그 결과인 프로필 쌍 응답 표를 봅니다.
 * @details 언리얼 Project Settings > Collision(프리셋 · 채널 표) 자리다. 상태와 명령은 `CollisionResponseEditModel`(ImGui 없음)이 들고, 되돌리기는 문서 패널의 원문 단계다.
 *          연 문서가 없으면 프로젝트의 물리 설정(`PhysicsSubsystem::kSettingsPath`)을 연다 — 이 표는 프로젝트에 하나다. 채널 · 프로필을 더하고 지우는 일은 카탈로그 편집기다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Input/Model/EditorInputActionNames.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/Asset/EditorAssetType.h"
#include "Editor/Panels/Physics/Model/CollisionResponseEditModel.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Physics/PhysicsSettings.h"
#include "Engine/Physics/PhysicsSubsystem.h"
#include "Engine/Serialization/Reference/AssetRefBase.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    /** @class CollisionResponsePanel @brief 파일 머리말 참고. */
    class CollisionResponsePanel : public EditorDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "collision_responses";

        CollisionResponsePanel();

        const utf8*        getPanelTitle() const override { return "Collision Responses"; }
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        bool               canAcceptDocumentPath( string_view assetPath ) const override;

        const CollisionResponseEditModel& getModel() const { return _model; }

    private:
        ToolAssetLoadResult loadDocument( string_view path ) override;
        string              captureDocumentText() const override { return _model.captureText(); }
        [[nodiscard]] bool  applyDocumentText( string_view text ) override { return _model.applyText( text ); }

        /** @brief 프로필 × 채널 격자입니다. 칸을 누르면 다음 응답으로 돌린다. 채널 기본을 쓰는 칸은 흐리게 보인다. */
        void drawResponseGrid();
        /** @brief 프로필 쌍의 결과 응답(약한 쪽)입니다 — 읽기만 한다. */
        void drawPairTable();

    private:
        CollisionResponseEditModel _model;
        uint8                      _bOpenRequested : 1; ///< 연 문서가 없어 프로젝트 물리 설정을 한 번 열었다
        [[maybe_unused]] uint8     _reserved       : 7;
    };

    namespace
    {
        struct CollisionResponsePanelInternal
        {
            static constexpr int32 kMaxTableColumn  = 64; ///< ImGui 표 열의 상한 — 채널 · 프로필은 32 이하라 넘지 않는다
            static constexpr int32 kNameColumnCount = 1;
            static constexpr int32 kPanelOrder      = 1345; ///< Tool 메뉴 차례 — Ragdoll Preview(1340) 다음  ///< 표 맨 앞의 프로필 이름 열
        };
    } // namespace

    SW_EDITOR_PANEL( CollisionResponsePanel, CollisionResponsePanel::kPanelID, EditorPanelCategory::Tool, CollisionResponsePanelInternal::kPanelOrder );

    CollisionResponsePanel::CollisionResponsePanel()
        : EditorDocumentPanel( EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus )
        , _model{}
        , _bOpenRequested{ SW_FALSE }
        , _reserved{ 0 }
    {
        _model.registerDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다
    }

    bool CollisionResponsePanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, PhysicsSettings::kAssetType );
    }

    ToolAssetLoadResult CollisionResponsePanel::loadDocument( string_view path )
    {
        if ( path.empty() )
            return ToolAssetLoadResult::Missing; // 아직 고르지 않았다
        return _model.loadDocument( path );
    }

    bool CollisionResponsePanel::saveDocument( AssetWriter& writer )
    {
        const optional<DiskPath> diskPath = getDocumentDiskPath();
        return diskPath.has_value() && _model.saveDocument( writer, *diskPath ); // 까닭은 상태 줄에 있다
    }

    void CollisionResponsePanel::drawDocumentContent()
    {
        updateFocusedDocument();
        // 이 표는 프로젝트에 하나다 — 고른 문서가 없으면 프로젝트의 물리 설정을 연다(다른 물리 설정 파일은 열기 막대로).
        const bool bHasDocument = getLoadedAssetPath().empty() == false || getMatchingFocusedPath().empty() == false;
        if ( bHasDocument == false && _bOpenRequested == SW_FALSE )
        {
            _bOpenRequested = SW_TRUE;
            requestOpenDocument( PhysicsSubsystem::kSettingsPath );
        }
        ensureDocumentLoaded();
        drawDocumentOpenBar( "collisionResponses" );

        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( isDocumentDirty() == false );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "collisionResponses", nullptr ); // 열기 막대의 콤보가 줄을 채워 다음 줄 첫 항목이 된다
        }
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "collisionResponses", nullptr );

        if ( isDocumentLoaded() )
        {
            drawResponseGrid();
            ImGui::Spacing();
            drawPairTable();
        }
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void CollisionResponsePanel::drawResponseGrid()
    {
        using Internal                         = CollisionResponsePanelInternal;
        const PhysicsSettings& physicsSettings = _model.getPhysicsSettings();
        const int32            columnCount     = static_cast<int32>( physicsSettings._listChannel.size() ) + Internal::kNameColumnCount;
        ImGui::TextUnformatted( SW_LOCTEXT( "EditorCollision", "ResponsesTitle", "Responses by profile and channel" ) );
        EditorWidgets::drawTooltip( SW_LOCTEXT( "EditorCollision", "ResponsesTip",
                                                "Click a cell to cycle Block, Overlap and Ignore. Two bodies use the weaker of the responses they give each other. Dim cells use the channel default." ) );
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX | ImGuiTableFlags_BordersInnerH;
        if ( columnCount > Internal::kMaxTableColumn )
            return;
        vector<EditorTableColumn> listTableColumn;
        listTableColumn.reserve( static_cast<size_t>( columnCount ) );
        listTableColumn.push_back( EditorTableColumn{ SW_LOCTEXT( "EditorCollision", "Profile", "Profile" ) } );
        for ( const CollisionChannelDef& channel : physicsSettings._listChannel )
        {
            listTableColumn.push_back( EditorTableColumn{ channel._name.c_str() } );
        }
        {
            const EditorTableScope table = EditorWidgets::beginHeaderTable( "##CollisionResponses", listTableColumn, kFlags, EditorSize::inherit() );
            if ( table.isOpen() == false )
                return;
            const Color& mutedColor = SW_THEME_COLOR( "Base", "TextMuted" );
            for ( uint32 profileIndex = 0; profileIndex < physicsSettings._listProfile.size(); ++profileIndex )
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( physicsSettings._listProfile[profileIndex]._name.c_str() );
                for ( uint32 channelIndex = 0; channelIndex < physicsSettings._listChannel.size(); ++channelIndex )
                {
                    ImGui::TableNextColumn();
                    bool bClicked{};
                    bool bReset{};
                    bool bHovered{};
                    {
                        const EditorIDScope idScope( static_cast<int32>( profileIndex * static_cast<uint32>( Internal::kMaxTableColumn ) + channelIndex ) );
                        const bool          bDefault = _model.isDefaultResponse( profileIndex, channelIndex ); // 채널 기본은 흐리게 — 적힌 줄만 진하다
                        bClicked                     = false;
                        {
                            EditorStyleScope textColor;
                            if ( bDefault )
                                textColor.push( EditorStyleColor{ ImGuiCol_Text, mutedColor } );
                            bClicked = EditorWidgets::drawSelectable( { LocalizedText::findEnum( _model.getResponse( profileIndex, channelIndex ) ) } );
                        }
                        bReset   = bDefault == false && EditorInputGUI::wasItemResetRequested(); // R10 — 휠클릭은 채널 기본으로
                        bHovered = ImGui::IsItemHovered();
                        EditorAutomationMarks::recordFormat( "collisionResponses.cell.%#.%#", profileIndex, channelIndex );
                    }
                    if ( bClicked )
                        (void)_model.cycleResponse( profileIndex, channelIndex ); // 바꿨으면 모델이 되돌리기 이름으로 알린다
                    else if ( bReset )
                        (void)_model.resetResponse( profileIndex, channelIndex );
                    // R13 — 칸 위 Ctrl+C · Ctrl+V 는 응답 이름을 복사 · 붙인다. 응답으로 읽히지 않는 클립보드는 붙이지 않는다.
                    if ( bHovered && EditorInputGUI::wasActionTriggered( EditorInputAction::PropertyCopyValue ) )
                        ImGui::SetClipboardText( getEnumName( _model.getResponse( profileIndex, channelIndex ) ) );
                    CollisionResponse pasted     = CollisionResponse::Block;
                    const utf8* const pClipboard = bHovered && EditorInputGUI::wasActionTriggered( EditorInputAction::PropertyPasteValue ) ? ImGui::GetClipboardText() : nullptr;
                    if ( pClipboard != nullptr && CollisionResponseEditModel::parseResponse( pClipboard, pasted ) )
                        (void)_model.setResponse( profileIndex, channelIndex, pasted );
                }
            }
        }
        EditorAutomationMarks::record( "collisionResponses.grid" );
    }

    void CollisionResponsePanel::drawPairTable()
    {
        using Internal                         = CollisionResponsePanelInternal;
        const PhysicsSettings& physicsSettings = _model.getPhysicsSettings();
        const CollisionLayers  layers          = physicsSettings.makeCollisionLayers();
        const int32            count           = static_cast<int32>( physicsSettings._listProfile.size() );
        const int32            columns         = count + Internal::kNameColumnCount;
        ImGui::TextUnformatted( SW_LOCTEXT( "EditorCollision", "PairsTitle", "Resulting response between profiles" ) );
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX | ImGuiTableFlags_BordersInnerH;
        if ( physicsSettings._listProfile.empty() || columns > Internal::kMaxTableColumn )
            return;
        vector<EditorTableColumn> listTableColumn;
        listTableColumn.reserve( static_cast<size_t>( columns ) );
        listTableColumn.push_back( EditorTableColumn{ SW_LOCTEXT( "EditorCollision", "Profile", "Profile" ) } );
        for ( const CollisionProfileDef& profile : physicsSettings._listProfile )
        {
            listTableColumn.push_back( EditorTableColumn{ profile._name.c_str() } );
        }
        const EditorTableScope table = EditorWidgets::beginHeaderTable( "##CollisionPairs", listTableColumn, kFlags, EditorSize::inherit() );
        if ( table.isOpen() == false )
            return;
        for ( int32 row = 0; row < count; ++row )
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted( physicsSettings._listProfile[static_cast<size_t>( row )]._name.c_str() );
            for ( int32 column = 0; column < count; ++column )
            {
                ImGui::TableNextColumn();
                const CollisionResponse response = layers.getResponse( static_cast<uint8>( row ), static_cast<uint8>( column ) );
                if ( response == CollisionResponse::Ignore )
                    EditorThemeUtil::textMuted( LocalizedText::findEnum( response ) );
                else
                    ImGui::TextUnformatted( LocalizedText::findEnum( response ) );
            }
        }
    }
} // namespace sw::editor
