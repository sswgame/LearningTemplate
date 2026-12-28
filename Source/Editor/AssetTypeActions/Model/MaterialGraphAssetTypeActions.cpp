#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphCooker.h"
#include "Dev/Tools/Material/MaterialGraphDef.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        static_assert( MaterialGraphDef::kAssetType._formatVersion == 0, "kNewGraphText 의 formatVersion 도 올린다 - 머티리얼 그래프는 판 올림 단계가 없다" );
        /** @brief 새 그래프의 틀입니다 — 출력 노드에 색 파라미터 하나가 이어진 가장 작은 그래프입니다. */
        constexpr const utf8* kNewGraphText = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialGraphDef formatVersion="0">
	<_nodes>
		<MaterialGraphNodeDef _name="BaseColor" _type="ColorParameter" _position="0,0">
			<_values>
				<MaterialGraphValue _name="Parameter" _value="_baseColor" />
			</_values>
		</MaterialGraphNodeDef>
		<MaterialGraphNodeDef _name="Out" _type="Output" _position="280,0">
			<_links>
				<MaterialGraphLink _pin="BaseColor" _fromNode="BaseColor" _fromPin="RGB" />
			</_links>
		</MaterialGraphNodeDef>
	</_nodes>
</MaterialGraphDef>
)";

        constexpr EditorNewAssetTemplate kMaterialGraphTemplate{ "matgraph", "Material Graph", "new_material", MaterialGraphDef::kExtension, nullptr, kNewGraphText, nullptr };

        /** @brief 그래프가 바뀌면 생성물을 다시 맞춥니다. 쓴 `.gen.material` 은 다음 감시 사건이 캐시와 자식 머티리얼로 잇는다(연쇄 리로드). */
        const EditorAssetMatchRule kMaterialGraphRules[] = {
            EditorAssetMatchRule::engineType( MaterialGraphDef::kAssetType, { nullptr, &MaterialGraphCooker::refreshForChangedSource, nullptr, AssetReferenceUse::ResolvedAtUse } ),
        };
    } // namespace

    SW_EDITOR_ASSET_TYPE( MaterialGraph, MaterialGraphDef::kAssetType.getNameText(), 505, "Material Graph", "Material Graphs", "Material Graph", SW_EDITOR_ICON_NAME( "Material" ), SW_THEME_COLOR_KEY( "Asset", "Material" ), true, false,
                          kMaterialGraphRules, &kMaterialGraphTemplate, nullptr );
} // namespace sw::editor
