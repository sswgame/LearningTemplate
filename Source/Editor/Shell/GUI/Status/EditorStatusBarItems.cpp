/**
 * @file EditorStatusBarItems.cpp
 * @brief 에디터 본체의 상태줄 항목(MVVM View)입니다 — 라이트 프로브 · 반사 프로브 베이크 진행과 Cancel 단추, 원본 임포트 진행과 덮어쓰기 확인 창. 값은 `EditorStatusViewModel` 이 모은다.
 * @details 일이 돌지 않을 때 항목은 아무것도 그리지 않는다. 세션은 명령 층(3)이고 그리기는 GUI 층(4)이라 항목을 여기 둔다.
 *          임포트는 몇 초에서 몇 분 걸리는데 에디터 스레드에서 돌지 않으므로(프레임이 멈추지 않는다) 돈다는 것만 알린다(`AssetHotReloadSubsystem`).
 *          기능 창이 가진 항목(맵 검사 수)은 그 창 파일이 같은 줄로 더한다.
 */
#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Editor/Shell/GUI/Status/EditorStatusBarItemRegistration.h"
#include "Editor/Shell/GUI/Status/Model/EditorStatusViewModel.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorStatusBarItemsInternal
        {
            /**
             * @brief 베이크하는 동안 진행 글과 Cancel 단추입니다. 라이트 프로브는 "Baking probes 2/3 (41 / 100)", 반사 프로브는 "Baking reflection probes 1/3" 이다.
             * @details 시나리오 light_probe_bake_cancel 이 라이트 프로브의 단추 표지를 누른다.
             */
            static void drawProbeBake( EditorProbeBakeType type )
            {
                EditorStatusViewModel::ProbeBakeStatus status;
                if ( EditorStatusViewModel::gatherProbeBake( type, status ) == false )
                    return;
                const bool                              bLight = type == EditorProbeBakeType::Light;
                fixed_string<constant::buffer::kMax128> label;
                if ( bLight )
                    formatstring( label, "Baking probes %#/%# (%# / 100)", status._done, status._total, static_cast<uint32>( status._itemProgress * constant::ratio::kPercent<float32> ) );
                else
                    formatstring( label, "Baking reflection probes %#/%#", status._done, status._total );
                ImGui::TextUnformatted( label.c_str() );
                ImGui::SameLine();
                const utf8* pStableID = bLight ? "Cancel##lightProbeBake" : "Cancel##reflectionProbeBake";
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Cancel" ), pStableID ) } ) )
                    EditorStatusViewModel::cancelProbeBake( type );
                EditorAutomationTags::record( bLight ? "statusBar.lightProbeBakeCancel" : "statusBar.reflectionProbeBakeCancel" );
            }

            static void drawLightProbeBake() { drawProbeBake( EditorProbeBakeType::Light ); }
            static void drawReflectionProbeBake() { drawProbeBake( EditorProbeBakeType::Reflection ); }

            /** @brief 바뀐 원본(모델 · 텍스처 · 높이장)을 워커에서 임포트하는 동안 "Importing assets: 1 running, 2 queued" 입니다. 임포트가 남긴 덮어쓰기 질문도 이 항목이 띄운다. */
            static void drawAssetImport()
            {
                drawAssetOverwrite();
                EditorStatusViewModel::AssetImportStatus status;
                if ( EditorStatusViewModel::gatherAssetImport( status ) == false )
                    return;
                fixed_string<constant::buffer::kMax128> label;
                formatstring( label, "Importing assets: %# running, %# queued", status._runningCount, status._queuedCount );
                ImGui::TextUnformatted( label.c_str() );
            }

            /** @brief 임포트가 제 산출물이 아닌 파일을 덮게 되면 띄우는 확인 창입니다(언리얼 임포트의 덮어쓰기 확인). 질문이 남은 동안 다른 팝업이 닫히면 연다. */
            static void drawAssetOverwrite()
            {
                constexpr const utf8*                  kPopupID = "Overwrite files that are not import outputs?";
                const vector<EditorAssetOverwriteRow>& listRow  = EditorStatusViewModel::gatherAssetOverwrite();
                if ( listRow.empty() )
                    return;
                // ImGui 는 같은 단에 다른 팝업을 열면 있던 팝업(저장 안 함 · 지우기 확인)을 닫는다. 그래서 아무 팝업도 없을 때만 연다. 열린 뒤에는 beginCenteredModal 이 이어 그린다.
                if ( ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopup ) == false )
                    EditorInputGUI::openPopup( kPopupID );
                const ScopedEditorPopup modal = EditorWidgets::beginCenteredModal( kPopupID );
                if ( modal.isOpen() == false )
                    return;
                for ( const EditorAssetOverwriteRow& row : listRow )
                {
                    ImGui::Text( "%s -> %s", row._sourcePath.c_str(), row._targetPath.c_str() );
                }
                ImGui::Separator();
                const bool bReplace = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Replace" ) } );
                EditorAutomationTags::record( "assetOverwrite.replace" );
                ImGui::SameLine();
                const bool bKeep = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Keep" ) } ) || EditorInputGUI::wasCancelPressed();
                EditorAutomationTags::record( "assetOverwrite.keep" );
                if ( bReplace == false && bKeep == false )
                    return;
                EditorStatusViewModel::answerAssetOverwrite( bReplace );
                ImGui::CloseCurrentPopup();
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorStatusBarItemRegistration, LightProbeBake, { "light_probe_bake", 90 }, &EditorStatusBarItemsInternal::drawLightProbeBake );
    SW_EDITOR_REGISTER( EditorStatusBarItemRegistration, ReflectionProbeBake, { "reflection_probe_bake", 91 }, &EditorStatusBarItemsInternal::drawReflectionProbeBake );
    SW_EDITOR_REGISTER( EditorStatusBarItemRegistration, AssetImport, { "asset_import", 95 }, &EditorStatusBarItemsInternal::drawAssetImport );
} // namespace sw::editor
