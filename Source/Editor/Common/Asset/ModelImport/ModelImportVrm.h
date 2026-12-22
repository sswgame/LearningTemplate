/**
 * @file ModelImportVrm.h
 * @brief VRM 아바타(humanoid · 표정 · 스프링 본 · 1인칭)를 읽어 아바타 파일과 캐릭터 프리팹을 씁니다.
 * @note 임포터 내부 전용입니다. 공개 API 는 `ModelImporter.h` 입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Editor/Common/Asset/ModelImport/ModelImporter.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include <cgltf.h>

namespace sw
{
    class AssetPaths;
} // namespace sw

namespace sw::editor
{
    struct VrmGltfNames;

    /**
     * @struct ModelImportVrm
     * @brief VRM 아바타(humanoid · 표정 · 스프링 본 · 1인칭)를 읽어 아바타 파일과 캐릭터 프리팹을 씁니다.
     */
    struct ModelImportVrm
    {
        /** @brief cgltf 데이터에서 glTF 번호 → 엔진 이름 테이블을 채웁니다(노드는 `makeNodeName`, 모프 타깃은 `makeMorphTargetName`). */
        static void populateVrmGltfNames( const cgltf_data& data, VrmGltfNames& outNames );

        /**
         * @brief VRM 이면(0.x `extensions.VRM` · 1.0 `extensions.VRMC_vrm`) 아바타 정보를 @p inoutResult 에 읽습니다. VRM 이 아니면 아무것도 하지 않습니다.
         * @return 번호가 범위를 벗어나는 등 잘못된 값이 있으면 오류를 남기고 false 를 반환합니다.
         */
        [[nodiscard]] static bool readVrmAvatar( const cgltf_data& data, string_view sourcePath, ModelImportResult& inoutResult );

        /** @brief 아바타 정보의 본이 스켈레톤에 있는지 봅니다. 없는 본은 경고합니다(런타임이 그 본을 건너뛴다). */
        static void warnMissingAvatarBones( const ModelImportResult& result, string_view sourcePath );

        /**
         * @brief 얼굴 리그 파일(`<stem>.facial.xml`)을 쓰는 모델이면 true 입니다. 아바타 파일은 스킨드 모델만 쓰므로(`writeVrmAvatar`) 스킨 없는 모델은 표정이 있어도 false 다.
         * @details 파일을 쓰는 쪽과 프리팹에서 가리키는 쪽이 이 판정 하나를 본다. 따로 판정하면 스킨 없는 VRM 의 프리팹이 쓰지 않은 파일을 가리킨다.
         */
        [[nodiscard]] static bool writesFacialRig( const ModelImportResult& result );
        /** @brief 후처리 리그 파일(`<stem>.rig.xml`)을 쓰는 모델이면 true 입니다(스킨드이고 스켈레톤에 스프링 본이 있다, `writesFacialRig` 와 같은 까닭). */
        [[nodiscard]] static bool writesSpringRig( const ModelImportResult& result );

        /** @brief 아바타 정보가 있으면 표정 · 스프링 본을 옆 폴더의 얼굴 리그 · 후처리 리그로 쓰고, 무시한 키를 경고로 알립니다. */
        [[nodiscard]] static bool writeVrmAvatar( const ModelImportResult& result, string_view sourcePath, const AbsolutePath& sideFolder, string_view stem );

        /**
         * @brief 구간 프리팹 `<옆 폴더>/<stem>.prefab.xml` 을 씁니다. 주 메시 컴포넌트(스킨드는 스켈레탈 메시, 아니면 메시, 첫 구간)와 구간마다 `MeshSectionComponent`,
         *        얼굴 리그 · 후처리 리그 파일이 있으면 `FacialAnimationComponent` · `PoseModifierComponent` 가 그 파일을 참조합니다. 구간이 없는 모델은 쓰지 않습니다.
         * @details 런타임은 이 프리팹을 스폰하면 구간마다의 머티리얼과 VRM 의 표정 · 스프링 본 · 1인칭 숨김(구간 가시성)을 쓴다. 적은 칸만 쓰고 나머지는 컴포넌트의 기본값이다.
         *          맵은 머티리얼이 여럿인 모델을 이 프리팹으로 놓는다(메시 하나에 머티리얼 하나인 컴포넌트로는 구간 하나만 그린다).
         */
        [[nodiscard]] static bool writeSectionPrefab( const AssetPaths& assetPaths, const ModelImportResult& result, const AbsolutePath& meshPath, const AbsolutePath& sideFolder, string_view stem );

        /** @brief 임포트 구간 표를 메시 구간(`MeshSection`)으로 바꿉니다. */
        static vector<MeshSection> makeMeshSections( const vector<ModelImportSection>& listSection );

        /** @brief 원본 바이트에 VRM 확장 이름(`"VRM"` · `VRMC_vrm`)이 있으면 true 입니다. 원본 해시에 아바타 형식 버전을 섞을지 정합니다. */
        static bool containsVrmExtension( const vector<uint8>& bytes );
    };
} // namespace sw::editor
