/**
 * @file BodySurfaceTransfer.h
 * @brief 몸 표면 옮기기 굽기 단계입니다. 몸의 체형 모프 델타와 스킨 가중치를 장비 메시로 옮깁니다.
 * @details 장비는 기본 체형에 한 번 만들고, 장비 정점마다 몸의 가장 가까운 삼각형을 찾아 연결한다(`SurfaceBinding::bindPoints`). 그 연결로 몸의 모프 델타와
 *          스킨 가중치를 옮기면 런타임은 몸과 같은 체형 가중치를 장비에도 적용한다. 참고: 언리얼 Mutable Skin Weights 전이, Character Creator 스마트 핏, Daz 오토핏.
 *          에디터의 모델 임포트(`ModelImporter`)만 부르는 굽기 단계라 에디터에 둔다 — 런타임은 옮긴 결과가 든 `.mesh` 만 읽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Data/Asset/BakeStepList.h"

namespace sw
{
    class Mesh;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct BodySurfaceTransfer
     * @brief 몸 표면 옮기기 굽기 단계입니다. 런타임 피팅 베이크(`CharacterMeshUtil::createBakedMesh`)와 달리 결과가 임포트 산출물이라 판을 가진다.
     */
    struct BodySurfaceTransfer
    {
        /** @brief 옮기기 결과를 바꾸는 수정마다 올리는 굽기 판입니다. 몸 메시 규칙(`body_surface`)이 있는 모델의 원본 해시에만 섞인다(`BakeStepList::mixVersions`). */
        static constexpr uint32 kBakeVersion = 0;

        /**
         * @brief 몸의 체형 모프와 스킨 가중치를 장비 메시로 옮깁니다. 장비 정점마다 몸의 가장 가까운 삼각형에 묶는다.
         * @details 옮긴 모프는 장비의 같은 이름 타깃을 바꾸고, 장비에만 있는 타깃은 남긴다. 스킨은 몸 스켈레톤(본 수)을 따른다. 묶이지 않은 정점(@p maxDistance 밖)은
         *          장비의 원래 스킨(없으면 첫 본)과 모프 0 이다. 그 수를 돌려주며, 0 이 아니면 부르는 쪽이 데이터 오류로 알린다(장비가 몸에서 너무 떨어졌다).
         * @param key 임포터의 굽기 단계 목록이 만든 키입니다(`BakeStepList::makeKey`). 판을 원본 해시에 섞는 목록 밖에서는 부를 수 없다.
         * @return 몸에 스킨이 없으면 오류를 남기고 장비를 바꾸지 않은 채 장비 정점 수를 돌려줍니다(아무것도 묶지 못했다).
         */
        static uint32 transfer( const BakeStepKey<BodySurfaceTransfer>& key, const Mesh& body, Mesh& inoutGarment, float32 maxDistance );
    };
} // namespace sw::editor
