#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"

#include "Editor/AssetTypeActions/EditorAssetThumbnailRenderer.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Engine/Rendering/Graphics/Core/ShaderSourceAsset.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 셰이더 — 다이아몬드(프리즘) 썸네일. */
        const EditorThumbnailActions s_shaderActions{ &EditorAssetThumbnailRenderer::drawShader };

        /**
         * @brief 저작 셰이더 소스입니다 — 원본(`ShaderSourceAsset`)과 include 조각(`ShaderIncludeAsset`) 두 엔진 종류의 접미사로 고른다. 엔진은 HLSL 전용이다.
         * @details 쿠킹된 바이너리(`shaders` 아래 `bin/`, 엔진 종류 `ShaderBinary`)는 넣지 않는다. 셰이더 소스로 세면 콘텐츠 브라우저가 빌드 출력 수백 개를 애셋으로 보여 준다.
         *          머티리얼 그래프의 입력인 `.hlsli`(CustomFunction 이 붙여 넣는다)와 팩 노드 선언(`.matnodes.xml`)은 바뀌면 생성물을 다시 맞춘다(언리얼 · 유니티의 Custom HLSL 자동 리임포트).
         *          `.hlsl` 은 감시하지 않는다 — 셰이더 재컴파일은 손으로 한다(`ShaderRecompiler`, 언리얼 RecompileShaders).
         */
        const EditorAssetTypeRegistration::MatchRule kArrShaderRule[] = {
            EditorAssetTypeRegistration::MatchRule::engineType( ShaderSourceAsset::kAssetType ),
            EditorAssetTypeRegistration::MatchRule::engineType( ShaderIncludeAsset::kAssetType, { nullptr, &AssetHotReloadSubsystem::requestMaterialGraphRefresh, nullptr, AssetReferenceUse::ResolvedAtUse } ),
            EditorAssetTypeRegistration::MatchRule::engineType( MaterialGraphNodeLibraryDef::kAssetType, { nullptr, &AssetHotReloadSubsystem::requestMaterialGraphRefresh, nullptr, AssetReferenceUse::ResolvedAtUse } ),
        };
    } // namespace

    SW_EDITOR_ASSET_TYPE( Shader, EditorAssetTypeIDs::kShader, 400, "Shader", "Shaders", nullptr, SW_EDITOR_ICON_NAME( "Shader" ), SW_THEME_COLOR_KEY( "Asset", "Shader" ), true, true, kArrShaderRule, nullptr, &s_shaderActions );
} // namespace sw::editor
