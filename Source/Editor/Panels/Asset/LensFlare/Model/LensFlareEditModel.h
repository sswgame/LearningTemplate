/**
 * @file LensFlareEditModel.h
 * @brief 렌즈 플레어(`*.lensflare.xml`)의 편집 모델 — 원소를 더하고 빼고 칸을 고치며, 빛 자리를 주면 원소마다 놓일 스프라이트를 냅니다. ImGui 를 모릅니다.
 * @details 스프라이트의 자리 · 크기 · 가장자리 감쇠는 렌더러가 쓰는 `LensFlareSpriteBuffer::computeSprites` 하나로 계산한다. 미리 보기가 게임과 다른 식을 두지 않는다.
 *          유니티 Lens Flare (SRP) 에셋 인스펙터(원소 목록과 미리 보기)와 같은 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Engine/Rendering/Graphics/Lighting/LensFlareAsset.h"

namespace sw::editor
{
    /** @brief 미리 보기에 놓이는 스프라이트 하나입니다. 자리 · 크기는 화면 높이가 2 인 평면(가로 [-화면비, 화면비], 세로 [-1, 1], 위가 +)의 단위다. */
    struct LensFlarePreviewSprite
    {
        float2         _center{};
        float2         _halfSize{};
        float3         _color{}; ///< 가장자리 감쇠를 곱한 색(HDR, 선형). 빛은 흰색 1 이다
        LensFlareShape _shape{ LensFlareShape::Glow };
    };

    /**
     * @class LensFlareEditModel
     * @brief 파일 머리말 참고. 원소 번호는 `LensFlareAsset::_listElement` 의 번호이자 문서 순서다.
     */
    class SW_EDITOR_API LensFlareEditModel final : public CatalogDomainEditModel
    {
    public:
        /** @brief 더한 원소가 원본보다 축을 따라 나아가는 거리입니다. 같은 자리에 겹치면 더한 것이 보이지 않는다. */
        static constexpr float32 kNewElementAxisStep = 0.25f;

        explicit LensFlareEditModel( CommandStack& stack );

        /** @brief 런타임 로더가 읽은 플레어입니다. 읽지 못한 문서면 원소가 없다. */
        const LensFlareAsset& getFlare() const { return _flare; }
        /** @brief 원소마다의 문서 원소 번호입니다. */
        const vector<int32>& getFlareElements() const { return _listFlareElement; }
        /** @brief 원소 @p index 의 모양 이름(문서에 적힌 글)입니다. */
        string getShapeText( uint32 index ) const;

        /** @brief 원소 @p index 를 복사해 바로 뒤에 놓습니다. 축 위로 `kNewElementAxisStep` 만큼 나아간 자리다. */
        [[nodiscard]] bool addFlareElement( uint32 index );
        /** @brief 원소 @p index 를 뺍니다. 마지막 남은 원소는 로더가 거절한다. */
        [[nodiscard]] bool removeFlareElement( uint32 index );

        /**
         * @brief 빛이 평면의 @p light 에 있을 때 원소마다의 스프라이트를 원소 순서로 담습니다(먼저 비운다).
         * @param aspect 화면의 가로 / 세로입니다.
         * @details 빛이 화면 밖이거나 가장자리에서 다 꺼졌으면 비어 있다. 아니면 원소마다 하나다.
         */
        void collectSprites( const float2& light, float32 aspect, vector<LensFlarePreviewSprite>& outListSprite ) const;

    private:
        /** @brief 텍스처와 모양은 함께 고친다 — Image 원소만 텍스처를 적을 수 있어(`LensFlareAsset::validate`) 한 칸만 고치면 로더가 거절한다. */
        [[nodiscard]] bool setField( int32 element, string_view name, string_view text ) override;
        bool               loadRuntime( string_view text ) override;
        void               rebuildRows() override;

    private:
        LensFlareAsset                           _flare;            ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<int32>                            _listFlareElement; ///< 문서의 원소 번호(문서 순서)
        vector<shared_ptr<const LensFlareAsset>> _listSoloFlare;    ///< 원소 하나만 든 사본. `computeSprites` 가 Image 를 뒤로 모아도 원소와 짝이 맞는다
    };
} // namespace sw::editor
