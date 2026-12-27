/**
 * @file ConquestMapEditModel.h
 * @brief 횡스크롤 정복 데이터(`*.conquest.xml`)의 거점 편집 모델 — 거점의 자리와 전선이 놓인 범위. ImGui 를 모릅니다.
 * @details 거점 값은 런타임 카탈로그(`ConquestCatalog`)가 읽은 것을 쓴다(`<Site>` 는 문서 순서로 들어가 번호가 맞는다). 병종 · 건물 · 규칙은 카탈로그 편집기가 고친다.
 *          범위 · 규칙(중립 거점은 수비를 둘 수 없다)의 판정은 로더의 것이고 기반(`CatalogDomainEditModel`)이 로더가 거절하는 편집을 넣지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/ConquestCatalog.h"

namespace sw::editor
{
    /**
     * @class ConquestMapEditModel
     * @brief 파일 머리말 참고. 거점 번호는 `ConquestCatalog::getSites` 의 번호다.
     */
    class ConquestMapEditModel final : public CatalogDomainEditModel
    {
    public:
        explicit ConquestMapEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        /** @brief 런타임 로더가 읽은 카탈로그입니다. `getSiteElements` 가 비었으면(읽지 못한 문서) 보지 않는다. */
        const ConquestCatalog& getCatalog() const { return _catalog; }
        /** @brief 거점의 `<Site>` 원소 번호(카탈로그 순서 = 문서 순서)입니다. */
        const vector<int32>& getSiteElements() const { return _listSiteElement; }
        /** @brief 모든 거점과 그 점령 반경을 담는 x 범위(왼쪽, 오른쪽)입니다. 거점이 없으면 (0, 0) 입니다. */
        float2 computeFrontRange() const;

        /** @brief 거점의 자리(`x`)를 적습니다. 지금 값과 같으면 단계를 남기지 않고 false 입니다. */
        [[nodiscard]] bool setSitePosition( uint32 site, float32 x );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;

    private:
        ConquestCatalog _catalog;         ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<int32>   _listSiteElement; ///< `<Site>` 원소
    };
} // namespace sw::editor
