/**
 * @file OutfitAtlasDef.h
 * @brief 옷차림 아틀라스 임포트 — 부품 메시와 부품 텍스처를 읽어, 텍스처를 한 장에 모으고 UV 를 옮긴 병합 메시(`.mesh`)와 아틀라스 텍스처(DDS)를 씁니다.
 * @details 계산은 엔진의 `OutfitAtlasLayout` · `OutfitAtlasHooks` · `OutfitAtlasComposer` · `CharacterMeshUtil::mergeMeshes` 가 하고, 이 파일은 읽기 · 쓰기와 정의 파일만 맡는다.
 *          정의는 임포트 원본이다(`Content_Raw/<도메인>/outfitatlases/<y>.outfitatlas.xml` → `Content/<도메인>/outfitatlases/<y>.mesh`, 유니티 ScriptedImporter 자리). 일괄 임포트(`AssetImportDigestUtil`)가
 *          스탬프로 대조하고, 원본 해시에는 정의 글 · 부품 메시 · 맵 원본 이미지 바이트 · 맵의 텍스처 규칙과 굽기 판(`kBakeVersion`)이 든다. 결과 경로는 정의 경로에서 나온다(정의에 적지 않는다).
 *          정의(`*.outfitatlas.xml`)의 예:
 *          @code
 *          <OutfitAtlas group="Outfit" size="1024" padding="4">
 *            <Part name="Torso" mesh="game/x/models/torso.mesh"/>
 *            <Part name="Legs" mesh="game/x/models/legs.mesh"/>
 *            <Map name="BaseColor" rule="Albedo">
 *              <Source part="Torso" texture="raw/game/x/textures/torso_basecolor.png"/>
 *              <Source part="Legs" texture="raw/game/x/textures/legs_basecolor.png"/>
 *            </Map>
 *          </OutfitAtlas>
 *          @endcode
 *          배치는 첫 `Map` 의 텍스처 크기로 정하고, 다른 `Map`(법선 · 거칠기 …)은 부품마다 같은 크기여야 한다(같은 배치를 쓴다). 아틀라스는 메시 옆 폴더에 맵마다 BC DDS 한 장과
 *          쿠킹 묶음마다 곁 변형(`basecolor.astc.dds` …, `TextureImporter::cookTextureVariantImage`)이다(`makeMapTexturePath` — 모델 임포트의 임포스터 아틀라스와 같은 자리).
 *          원본 트리에 생성 이미지를 두지 않으므로 정의를 지우면 일괄 임포트가 옆 폴더째 거둔다.
 *          결과 메시는 구간 하나(그룹 이름)이고, 그 구간을 그리는 머티리얼이 아틀라스 텍스처를 가리킨다(손으로 만든다). 0..1 밖 UV(타일링)를 가진 부품은 아틀라스에 앉힐 수 없어 굽기를 거절한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Asset/AssetImportDigestUtil.h"
#include "Editor/Common/EditorExports.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Asset/BakeStageList.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetPaths;

    struct TextureFormatFamily;
} // namespace sw

namespace sw::editor
{
    struct OutfitAtlasBakeResult;

    class TextureImportConfig;

    /** @brief 정의의 부품 하나입니다(이름과 메시 경로). */
    REFLECT()
    struct OutfitAtlasPartDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        /** @brief 부품 메시입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`, 같은 이름의 다른 칸과 저장 꼴이 같다). */
        PROPERTY( Required )
        AssetRef<MeshAssetFormat> _mesh;
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 정의의 텍스처 하나입니다(부품과 이미지 경로). */
    REFLECT()
    struct OutfitAtlasSourceDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _part{};
        PROPERTY( Required )
        DataPath _texture; ///< 이미지 원본(.png 등 — 아틀라스로 굽기 전 파일이라 쿠킹본 종류가 아니다)
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 정의의 텍스처 종류 하나입니다(예: BaseColor) — 부품마다 이미지 하나로 아틀라스 텍스처 하나를 만든다. */
    REFLECT()
    struct OutfitAtlasMapDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        /** @brief 아틀라스를 DDS 로 구울 텍스처 임포트 규칙 이름(`TextureImportConfig.json`)입니다. 비면 기본 규칙이다. 결과가 원본 폴더 밖이라 경로 패턴으로 고르지 않는다. */
        PROPERTY()
        string                       _rule{};
        vector<OutfitAtlasSourceDef> _listSource{};
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 아틀라스 굽기 정의입니다. 수치의 기본값은 이 형식의 초기값이 정본입니다. */
    REFLECT()
    struct SW_EDITOR_API OutfitAtlasDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _group{};
        PROPERTY( Min = 1 )
        int32 _size{ 1024 };
        PROPERTY( Min = 0 )
        int32                      _padding{ 4 };
        vector<OutfitAtlasPartDef> _listPart{};
        vector<OutfitAtlasMapDef>  _listMap{};

        // 아틀라스 임포트입니다(전부 static).
        /** @brief 정의 파일의 접미사입니다. */
        static constexpr string_view kExtension = ".outfitatlas.xml";
        /** @brief 정의(임포트 원본, `raw/<x>/outfitatlases/…`)와 병합 메시(`imported/<x>/outfitatlases/…`)가 함께 쓰는 폴더 이름입니다(정체성 규칙 `AssetIdentity.json` 의 산출물 폴더). */
        static constexpr string_view kImportFolder = "outfitatlases";
        /** @brief 굽기 판입니다. 결과 바이트가 바뀌는 수정이면 올린다 — 모든 정의의 스탬프가 어긋나 한 번 다시 굽는다(`BakeStageList.h`). */
        static constexpr uint32 kBakeVersion = 0;

        /** @brief XML 본문에서 정의를 읽습니다. 모르는 속성 · 원소, 빠진 필수 값, 부품에 없는 이름, 부품마다 텍스처가 하나씩 아닌 `Map` 은 오류입니다. */
        [[nodiscard]] static bool loadFromDetachedText( string_view xmlText, string_view sourceName, OutfitAtlasDef& outDef );
        /** @brief 에셋 경로의 정의 파일을 읽습니다. */
        [[nodiscard]] static bool loadFromAsset( const AssetID& assetID, OutfitAtlasDef& outDef );
        /**
         * @brief 콘텐츠 루트 @p contentRoot 기준 정의 경로의 병합 메시 경로입니다(`Content_Raw/<x>/outfitatlases/<y>.outfitatlas.xml` → `Derived/Imported/<x>/outfitatlases/<y>.mesh`).
         *        원본 폴더 아래가 아니거나 접미사가 다르면 빈 경로입니다.
         */
        [[nodiscard]] static AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& defFile );
        /** @brief 원본 id @p path(`raw/<x>/outfitatlases/…`)가 원본 폴더(`kImportFolder`) 아래의 정의면 true 입니다. 에디터 종류 판정과 핫 리로드가 같은 답을 쓴다. */
        [[nodiscard]] static bool isRawDefPath( string_view path );
        /** @brief 병합 메시 @p meshFile 옆 폴더의 맵 @p mapName 아틀라스 자리입니다(`<x>/outfitatlases/<y>.mesh` + BaseColor → `<x>/outfitatlases/<y>/basecolor.dds`). */
        [[nodiscard]] static AbsolutePath makeMapTexturePath( const AbsolutePath& meshFile, const hashed_string& mapName );
        /**
         * @brief 정의대로 굽습니다 — 메시와 이미지를 읽고, 배치하고, 병합 메시를 @p meshFile 에, 맵마다 아틀라스를 맵 규칙의 DDS 와 @p listCookFamily 의 곁 변형으로 옆 폴더(`makeMapTexturePath`)에 씁니다.
         * @details 옆 폴더의 앞 판은 먼저 지운다 — 정의에서 빠진 맵의 DDS 가 남지 않게.
         * @param key 임포터가 판을 섞은 값에서만 나온다(`OutfitAtlasDef::importAllAtlases`).
         * @param listCookFamily 쿠킹 묶음(`TextureFormatFamily::resolveCookFamilies`)입니다.
         * @return 읽을 수 없거나, 아틀라스에 다 앉지 않거나, 이미지 크기가 맞지 않거나, 0..1 밖 UV 가 있거나, 맵 규칙이 없거나, 쓸 수 없으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool bake( const BakeStageKey<OutfitAtlasDef>& key, const AssetPaths& assetPaths, const TextureImportConfig& textureConfig, const vector<TextureFormatFamily>& listCookFamily,
                                        const OutfitAtlasDef& def, const AbsolutePath& meshFile, OutfitAtlasBakeResult& outResult );
        /**
         * @brief 콘텐츠 루트 아래 모든 정의를 스탬프와 대조하고, @p mode 가 Apply 이면 어긋난 것을 굽습니다. 모델 임포트(`--import-models` · `--check-models`)가 모델 다음에 부른다.
         * @details 부품 메시가 모델 임포트 결과라 모델 대조가 끝난 뒤에 돈다.
         *          shortcut: 정의가 몇 개뿐이라 이 스레드에서 직렬로 돈다. 수십 개를 넘어 느려지면 작업 시스템을 넘긴다.
         */
        [[nodiscard]] static AssetImportSummary importAllAtlases( const AssetPaths& assetPaths, WriteMode mode );
        /** @brief 핫 리로드 묶음의 정의를 굽습니다(`AssetImportDigestUtil::importChangedSources`). 워커에서 불린다. */
        static void importChangedSources( AssetSourceBatch& batch );
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 굽기 결과의 요약입니다. */
    struct OutfitAtlasBakeResult
    {
        uint32         _partCount{ 0 };
        uint32         _vertexCount{ 0 };
        string         _meshPath{};
        vector<string> _listTexturePath{};
    };
} // namespace sw::editor
