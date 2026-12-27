/**
 * @file MatchModeEditModel.h
 * @brief 매칭 모드 카탈로그(`*.matchmodes.xml`)의 편집 모델 — 모드를 더하고 빼고 칸을 고치며, 기다린 시간에 따른 실력 허용 범위를 잽니다. ImGui 를 모릅니다.
 * @details 값은 런타임 카탈로그(`MatchModeCatalog`)가 읽은 것이고 이 모델은 모드마다 문서의 원소 번호만 짝지어 든다. 규칙(id 형식 · 칸의 범위 · 정원을 넘는 시작 인원)은 매칭 서버와 같은
 *          `MatchModeDef::describeRuleErrors` 이고, 실력 범위도 매칭 대기열이 쓰는 `MatchModeDef::computeRatingWindow` 그대로다.
 *          AWS GameLift FlexMatch 의 규칙 집합 편집 · 검증, PlayFab Matchmaking 의 대기열 규칙(통계 확장 규칙) 화면 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchModeCatalog.h"

namespace sw::editor
{
    /**
     * @class MatchModeEditModel
     * @brief 파일 머리말 참고. 모드 번호는 `getCatalog()` 의 목록 번호이자 문서 순서다(새 모드는 끝에 붙는다).
     */
    class MatchModeEditModel final : public CatalogDomainEditModel
    {
    public:
        explicit MatchModeEditModel( CommandStack& stack );

        /** @brief 런타임 로더가 읽은 카탈로그입니다. 읽지 못한 문서면 비어 있다. */
        const MatchModeCatalog& getCatalog() const { return _catalog; }
        /** @brief 모드마다의 `<Mode>` 원소 번호입니다. */
        const vector<int32>& getModeElements() const { return _listModeElement; }

        /** @brief 겹치지 않는 id 의 모드를 끝에 더합니다. 경기 시한은 기본값이 없는 필수 칸이라 마지막 모드의 것을 잇는다. */
        [[nodiscard]] bool addMode();
        [[nodiscard]] bool removeMode( uint32 mode );

        /**
         * @brief 모드 @p mode 의 티켓이 기다린 초(0 · 1 · … · `_maxWait`)마다 받는 실력 차이를 @p outListWindow 에 담습니다(먼저 비운다).
         * @details 매칭 대기열도 온전한 초마다 넓히므로 초 하나가 표본 하나다. 그런 모드가 없으면 비어 있다.
         */
        void collectRatingWindows( uint32 mode, vector<float32>& outListWindow ) const;

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;

    private:
        MatchModeCatalog _catalog;         ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<int32>    _listModeElement; ///< `<Mode>` 원소 번호(문서 순서)
    };
} // namespace sw::editor
