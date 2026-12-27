/**
 * @file HapticEffectEditModel.h
 * @brief 진동 효과(`*.haptic.xml`)의 편집 모델 — 키를 더하고 빼고 칸을 고치며, 두 모터의 곡선을 그릴 표본을 냅니다. ImGui 를 모릅니다.
 * @details 값은 런타임 정의(`HapticEffectDef`)가 읽은 것이고 이 모델은 키마다 문서의 원소 번호만 짝지어 든다. 규칙(첫 키는 0 초 · 늘어나는 시각 · 세기 [0, 1])은 정의의 `validate`,
 *          곡선은 재생이 쓰는 `HapticEffectDef::evaluate` 하나다. 언리얼 Force Feedback Effect 편집기(채널 곡선)와 같은 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"

namespace sw::editor
{
    /**
     * @class HapticEffectEditModel
     * @brief 파일 머리말 참고. 키 번호는 `HapticEffectDef::_listKey` 의 번호이자 문서 순서다.
     */
    class SW_EDITOR_API HapticEffectEditModel final : public CatalogDomainEditModel
    {
    public:
        /** @brief 마지막 키 뒤에 더하는 키의 간격입니다. */
        static constexpr Duration kNewKeyInterval = Duration::fromMilliseconds( 100 );

        explicit HapticEffectEditModel( CommandStack& stack );

        /** @brief 런타임 로더가 읽은 효과입니다. 읽지 못한 문서면 키가 없다. */
        const HapticEffectDef& getEffect() const { return _effect; }
        /** @brief 키마다의 원소 번호입니다. */
        const vector<int32>& getKeyElements() const { return _listKeyElement; }

        /** @brief 키 @p key 바로 뒤에 키를 더합니다. 다음 키와의 가운데 시각 · 세기라 곡선은 그대로다. 마지막 키면 `kNewKeyInterval` 뒤에 같은 세기로 선다. */
        [[nodiscard]] bool addKey( uint32 key );
        /** @brief 키를 뺍니다. 첫 키를 빼면 다음 키가 0 초로 온다(효과는 0 초에 시작해야 한다). 마지막 남은 키는 로더가 거절한다. */
        [[nodiscard]] bool removeKey( uint32 key );

        /** @brief 0 초에서 길이까지 같은 간격 @p sampleCount(2 이상)개로 읽은 두 모터의 세기를 담습니다(먼저 비운다). 끝난 뒤의 반복은 곡선에 담지 않는다. */
        void collectCurves( uint32 sampleCount, vector<float32>& outListLow, vector<float32>& outListHigh ) const;

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;

    private:
        HapticEffectDef _effect;         ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<int32>   _listKeyElement; ///< 키 원소 번호(문서 순서)
    };
} // namespace sw::editor
