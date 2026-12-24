/**
 * @file ModelImportMaterial.h
 * @brief VRM 툰 머티리얼을 읽고, 합친 메시를 (머티리얼, 1인칭 가시성) 구간으로 나누고, 구간 텍스처 원본과 머티리얼 파일을 씁니다.
 * @note 임포터 내부 전용입니다. 공개 API 는 `ModelImporter.h` 입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Editor/Common/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Common/Asset/ModelImport/ToonMaterialDef.h"
#include "Editor/Common/Asset/ModelImport/VrmAvatarDef.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"

#include <cgltf.h>

namespace sw::editor
{
    struct ModelImportPBRMaterial;
    struct ModelImportResult;
    struct ModelImportTexture;
} // namespace sw::editor

namespace sw
{
    class AssetPaths;
    struct AssetImportOverride;
    struct AssetMeta;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct ModelImportMaterial
     * @brief VRM 툰 머티리얼을 읽고, 합친 메시를 (머티리얼, 1인칭 가시성) 구간으로 나누고, 구간 텍스처 원본과 머티리얼 파일을 씁니다.
     */
    struct ModelImportMaterial
    {
        /**
         * @brief VRM 이면 glTF 머티리얼마다 툰 머티리얼 값을 읽습니다(0.x 는 `extensions.VRM.materialProperties`, 1.0 은 `VRMC_materials_mtoon`).
         * @param outListToon glTF 머티리얼 순서의 툰 머티리얼입니다. VRM 이 아니면 비어 있습니다.
         * @return 모르는 키나 값이 있으면 오류를 남기고 false 를 반환합니다.
         */
        [[nodiscard]] static bool readToonMaterials( const cgltf_data& data, string_view sourcePath, vector<ToonMaterialDef>& outListToon,
                                                     vector<string>& outListIgnored );

        /**
         * @brief 일반 glTF(VRM 아님)에 머티리얼이 여럿이고 그중 기본색 텍스처가 있는 것이 있으면 모든 머티리얼을 @p inoutResult 의 `_listPBRMaterial` 에 읽습니다(glTF 순서).
         * @details 그런 모델은 머티리얼마다 구간이 된다(언리얼 · 유니티 · Godot 의 머티리얼 슬롯 · 서브메시 · 서피스와 같다 — 첫 머티리얼만 쓰면 나머지 면이 엉뚱한 텍스처로 그려진다).
         *          텍스처 없는 머티리얼만 여럿이면 지금처럼 색을 정점에 구운 메시 하나다(구간 없음). 이름은 glTF 이름(없으면 `material<번호>`)의 파일 이름 꼴이다.
         * @return 원본이 가리키는 바깥 이미지 파일을 읽지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool readSectionPBRMaterials( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult );

        /**
         * @brief 합친 메시의 삼각형을 (머티리얼, 1인칭 가시성) 묶음마다 이어 놓고 구간 표를 만듭니다. 메시는 한 벌이다 — 구간은 그 메시의 정점 범위다(`MeshSection`).
         * @param listMaterialName glTF 머티리얼마다의 이름입니다(툰 · PBR 머티리얼 표의 이름). 이 표 밖의 머티리얼을 쓰는 삼각형은 어느 구간에도 들지 않는다.
         * @details 1인칭 가시성은 VRM firstPerson 의 glTF 메시마다 값이다. Auto(적지 않은 메시 포함)는 UniVRM 과 같이 1인칭 본(머리) 아래 본에 가중치가 있는
         *          꼭짓점을 하나라도 가진 삼각형을 3인칭 전용으로, 나머지를 둘 다로 나눈다(VRM 이 아니면 아바타가 비어 모두 둘 다다). 묶음 안의 순서는 정점 캐시 ·
         *          오버드로 최적화를 묶음마다 따로 한다. 삼각형이 없는 묶음은 빠진다. 구간 이름은 머티리얼 파일 이름이고, 가시성이 둘 다가 아니면 `_tp` · `_fp` 를 붙인다.
         */
        static void populateMaterialSections( ModelImportUtil::ImportMesh& inoutBody, const cgltf_data& data, const vector<string>& listMaterialName, ModelImportResult& inoutResult );

        /** @brief glTF 메시의 VRM 1인칭 가시성을 찾습니다. 적지 않은 메시(와 nullptr)는 Auto 입니다. 이름은 `ModelImportUtil::makeMeshName` 입니다. */
        [[nodiscard]] static VrmFirstPersonMode findFirstPersonMode( const cgltf_data& data, const VrmAvatarDef& avatar, const cgltf_mesh* pMesh );

        /** @brief 삼각형의 꼭짓점 중 머리 아래 본(`listHeadBone[본] == SW_TRUE`)에 가중치가 있는 것이 하나라도 있는지 알려 줍니다. */
        [[nodiscard]] static bool triangleTouchesHead( const ModelImportUtil::ImportMesh& body, const vector<uint8>& listHeadBone, size_t triangle );

        /**
         * @brief 구간 머티리얼이 쓰는 텍스처의 원본 이미지 바이트를 모읍니다. glTF 텍스처 번호로 찾으며, 파일 이름은 이미지 이름입니다(겹치면 번호를 붙인다).
         * @details 내장 이미지(bufferView)는 바이트 그대로, data URI 이미지(`data:image/…;base64,`)는 풀어서 가져오고, 바깥 파일(uri)은 원본 트리 안에서 읽는다(`readImageBytes`).
         * @return 원본이 가리키는 바깥 이미지 파일을 읽지 못하면 오류를 남기고 false 입니다(임포트 실패).
         */
        [[nodiscard]] static bool collectSectionTextures( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult );

        /**
         * @brief 머티리얼 구간의 머티리얼(VRM 은 툰, 일반 glTF 는 PBR)과 그 텍스처 원본을 씁니다. 구간 자체는 본 메시(`<y>.mesh`)의 `SECT` 덩어리다 — 구간 메시를 따로 쓰지 않는다.
         * @details 머티리얼 값은 공유 저장소에 한 벌(`writeSharedMaterial`)이고 슬롯은 `<x>/materials/<모델>/<머티리얼>.material` 한 줄이다(엔진 툰 · PBR 머티리얼이 부모다). 같은 머티리얼의 구간 여럿(1인칭 가시성이 다른)은 파일 하나를 쓴다.
         *          PBR 구간의 텍스처는 `writePBRMaterial` 과 같은 규칙이다. 내장 이미지는 공유 원본으로 꺼낸다(`writeEmbeddedImage`).
         *          머티리얼은 텍스처 임포트(`App --import-textures`)가 만들 DDS 를 가리킨다. 원본은 텍스처 임포트의 스탬프가 지킨다.
         */
        [[nodiscard]] static bool writeMaterialSections( const AssetPaths& assetPaths, const ModelImportResult& result, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder );

        /**
         * @brief 일반 glTF 의 첫 금속도 · 거칠기 머티리얼(기본색 텍스처가 있는 것)을 읽어 @p inoutResult 의 `_pbrMaterial` 에 담습니다. 없으면 아무것도 하지 않습니다.
         * @details 구간 없는 메시(정적 · 스킨드)의 머티리얼이다 — 텍스처 머티리얼이 있는데 머티리얼이 여럿인 모델은 구간으로 나뉘어(`readSectionPBRMaterials`) 여기에 오지 않는다.
         * @return 원본이 가리키는 바깥 이미지 파일을 읽지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool readPBRMaterial( const cgltf_data& data, const AbsolutePath& sourcePath, ModelImportResult& inoutResult );
        /** @brief 기본색 텍스처가 있는 첫 금속도 · 거칠기 머티리얼입니다(구간 없는 메시가 PBR 머티리얼로 옮기는 것). 없으면 nullptr 입니다. */
        [[nodiscard]] static const cgltf_material* findTexturedPBRMaterial( const cgltf_data& data );
        /**
         * @brief 읽은 PBR 머티리얼의 내장 텍스처 원본(`writeEmbeddedImage`)과 머티리얼(`writeSharedMaterial`)을 씁니다.
         * @details 텍스처의 쓰임은 glTF 머티리얼 칸이 정한다(기본색 → Color, 노멀 → Normal, 금속도 거칠기 → ORM). 머티리얼은 엔진 PBR 견본(`EngineDefaultAssets::_pbrMaterialTemplate`)을 부모로 다른 칸만 적는다.
         */
        [[nodiscard]] static bool writePBRMaterial( const AssetPaths& assetPaths, const ModelImportResult& result, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder );
        /** @brief glTF 머티리얼 하나를 PBR 머티리얼 값으로 읽습니다(@p rawName 이 머티리얼 · 텍스처 파일 이름의 바탕이다). 바깥 이미지 파일을 못 읽으면 false 입니다. */
        [[nodiscard]] static bool readPBRMaterialValues( const cgltf_material& material, const string& rawName, const AbsolutePath& sourcePath, ModelImportPBRMaterial& outPBR );
        /**
         * @brief PBR 머티리얼 견본(`EngineDefaultAssets::_pbrMaterialTemplate`)의 글과 경로를 읽습니다. 모델마다 한 번 읽어 머티리얼마다 넘긴다(머티리얼마다 기본 에셋 표 · 견본을 다시 읽지 않는다).
         * @return 읽지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool readPBRTemplate( const AbsolutePath& sourcePath, string& outTemplateText, string& outTemplatePath );
        /** @brief PBR 머티리얼 하나의 텍스처 원본과 머티리얼(슬롯 `makeSlotPath` + 공유 값)을 씁니다(`writePBRMaterial` 의 몸). 견본은 `readPBRTemplate`, 원본 서술은 `AssetImportPathFilter::readSourceMeta` 가 읽은 것이다. */
        [[nodiscard]] static bool writePBRMaterialFile( const AssetPaths& assetPaths, const ModelImportPBRMaterial& pbr, string_view fileStem, string_view templateText, string_view templatePath,
                                                        const AssetMeta& sourceMeta, const AbsolutePath& sourcePath, const AbsolutePath& sideFolder );
        /** @brief glTF 이미지 하나의 원본 바이트를 읽습니다(내장은 그대로, 바깥 파일은 원본 옆에서). 바깥 파일을 못 읽으면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool readImageBytes( const cgltf_image& image, const AbsolutePath& sourcePath, ModelImportTexture& outTexture );

        /** @brief 공유 머티리얼의 저장소 종류 폴더입니다(`ImportedAssetStore`). */
        static constexpr string_view kSharedMaterialKind = "materials";

        /** @brief 공유 머티리얼 한 벌입니다. */
        struct SharedMaterialText
        {
            string _key;  ///< 이름을 뺀 내용의 키이자 파일 이름 · 머티리얼 이름
            string _text; ///< 부모(견본)와 다른 칸만 적은 XML
        };

        /**
         * @brief 견본 @p templateText(경로 @p templatePath)에 값을 채운 @p fullText 를 견본과 다른 칸만 남긴 공유 머티리얼로 줄입니다. 값까지 같으면 이름이 달라도 같은 키입니다.
         * @details 두 글은 같은 견본을 읽어 고친 것이라 안 고친 속성의 글자가 같다. 칸 형식은 적지 않는다 — 셰이더 리플렉션이 정한다.
         * @return 글을 읽지 못하면 false 입니다.
         */
        [[nodiscard]] static bool makeSharedMaterialText( string_view fullText, string_view templateText, string_view templatePath, SharedMaterialText& outShared );
        /** @brief 공유 머티리얼을 가리키는 슬롯 파일 한 줄(`<MaterialDef formatVersion name parent/>`)입니다. */
        [[nodiscard]] static string makeSlotMaterialText( string_view fileStem, string_view sharedAssetID );
        /**
         * @brief 공유 머티리얼(`Content/<x>/materials/imported/<키>.material`)과 슬롯 파일을 씁니다. 원본이 원본 트리의 `models/` 아래가 아니거나 쓰지 못하면 false 입니다.
         * @details 원본 서술 @p sourceMeta 의 머티리얼 리맵(`_listMaterialRemap`)에 슬롯 @p fileStem 이 있으면 슬롯이 그 손 머티리얼(GUID 참조)을 가리키고 공유 머티리얼은 쓰지 않는다(유니티 externalObjects).
         *          서술은 부른 쪽이 모델마다 한 번 읽고, 읽지 못하면 리맵을 버리지 않고 임포트를 멈춘다.
         */
        [[nodiscard]] static bool writeSharedMaterial( const AssetPaths& assetPaths, string_view fullText, string_view templateText, string_view templatePath, string_view fileStem, const AssetMeta& sourceMeta,
                                                       const AbsolutePath& sourcePath, const AbsolutePath& sideFolder );
        /** @brief 옆 폴더가 @p sideFolder 인 모델의 슬롯 파일 자리 `<x>/materials/<모델>/<@p fileStem>.material` 입니다(`ModelImporter::makeImportedMaterialFolder`). */
        [[nodiscard]] static AbsolutePath makeSlotPath( const AbsolutePath& sideFolder, string_view fileStem );
        /** @brief 슬롯 파일이 가리키는 공유 머티리얼의 에셋 경로입니다(임포트가 쓰는 프리팹은 공유 파일을 바로 가리킨다). 읽지 못하면 빈 글입니다. */
        [[nodiscard]] static string findSharedMaterial( const AbsolutePath& sideFolder, string_view fileStem );
        /** @brief 툰 머티리얼 이미지의 공유 원본 묶음 폴더입니다. 커밋한 VRM 이미지(`dev/textures/extracted/vrm_character_textures/`)의 자리라 바꾸면 새 이름 · 새 GUID 로 다시 꺼낸다. */
        static constexpr string_view kToonImageGroup = "vrm_character_textures";

        /**
         * @brief 내장 이미지를 공유 원본(`Content_Raw/<x>/textures/extracted/<묶음 @p group>/<키>.<확장자>`)으로 꺼내고 텍스처 임포트가 만들 DDS 의 에셋 경로를 @p outAssetPath 에 담습니다.
         * @details 모델마다 꺼내면 같은 아틀라스를 쓰는 모델 수만큼 DDS 가 생긴다(KayKit Dungeon 19 벌). 바이트가 같으면 건드리지 않는다.
         *          쓰임 @p kind 는 이미지를 쓰는 glTF 머티리얼 칸이 정하고(기본색 · 노멀 · 금속도 거칠기) 새 원본의 `.meta` 에 선언한다. 이미지 이름은 보지 않는다.
         * @return 쓰지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool writeEmbeddedImage( const AssetPaths& assetPaths, const ModelImportTexture& texture, TextureKind kind, string_view group, const AbsolutePath& rawTextureFolder,
                                                      string& outAssetPath, const vector<AssetImportOverride>& listExtraOverride );

        /**
         * @brief 툰 머티리얼의 마스크 셋(`ToonMaterialDef::packMaskImage`)을 한 장으로 합쳐 공유 원본으로 꺼냅니다. 마스크가 없으면 @p outMaskPath 는 빕니다.
         * @return 원본을 디코드하지 못하거나 쓰지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool writeToonMask( const AssetPaths& assetPaths, const ModelImportResult& result, const ToonMaterialDef& toon, const AbsolutePath& sourcePath,
                                                 const AbsolutePath& rawTextureFolder, string& outMaskPath );

        /**
         * @brief 원본 경로에서 원본 텍스처 폴더를 구합니다(`Content_Raw/<x>/models/<y>.vrm` → `Content_Raw/<x>/textures/<y>`, 작업 도메인 사본도 같다). 원본 트리의 `models/` 아래가 아니면 빈 경로입니다.
         */
        static AbsolutePath makeRawTextureFolder( const AbsolutePath& sourcePath );
    };
} // namespace sw::editor
