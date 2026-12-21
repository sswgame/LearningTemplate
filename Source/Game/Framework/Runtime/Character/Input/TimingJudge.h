/**
 * @file TimingJudge.h
 * @brief 타이밍 판정입니다. 목표 시각과 누른 시각의 차이를 판정 창(가장 좁은 것부터)에 비교해 등급을 냅니다.
 * @details 리듬 게임의 Cool/Good/Bad/Miss, 턴제의 타이밍 공격(씨 오브 스타즈 · 마리오 RPG), 비대칭 공포의 스킬 체크, 격투의 저스트 프레임이 같은 계산입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /** @brief 판정 창 하나입니다. */
    REFLECT()
    struct TimingWindow
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _grade{};
        PROPERTY( Name = "early", Min = 0, Units = s )
        Duration _earlyWidth{ Duration::fromMilliseconds( 50 ) }; ///< 목표보다 이만큼 이르게까지
        PROPERTY( Name = "late", Min = 0, Units = s )
        Duration _lateWidth{ Duration::fromMilliseconds( 50 ) }; ///< 늦게까지
        PROPERTY()
        int32 _score{ 0 };
        PROPERTY()
        bool _bBreaksCombo{ false };
    };
} // namespace sw

namespace sw
{
    /** @brief 판정 결과입니다. */
    struct TimingResult
    {
        const TimingWindow* _pWindow{ nullptr }; ///< 없으면 창 밖(누름을 무시하거나 놓침으로)
        float32             _offset{ 0.0f };     ///< 누른 시각 - 목표 시각. 음수면 이르다

        bool isHit() const { return _pWindow != nullptr; }
        bool isEarly() const { return _offset < 0.0f; }
    };
} // namespace sw

namespace sw
{
    /**
     * @class TimingJudge
     * @brief 창은 좁은 것부터 봅니다. 이른 쪽과 늦은 쪽 폭을 따로 둘 수 있습니다. 입력 지연을 보정하려고 늦게 누르는 쪽을 너그럽게 둘 때 씁니다.
     *        XML: `<TimingWindows><Window grade="Cool" early="0.025" late="0.03" score="300"/>...</TimingWindows>`
     */
    class SW_GAME_API TimingJudge
    {
    public:
        void setWindows( const vector<TimingWindow>& listWindow );
        /**
         * @brief `<Window>` 자식들을 읽습니다. 깨진 값 · 음수 폭이 있으면 오류를 남기고 창 표를 바꾸지 않은 채 false 입니다.
         * @param pfnHandRead 창에 함께 적는 키트 속성(스킬 체크의 `bonus`)을 답합니다. 부르는 쪽이 따로 읽습니다.
         */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context, bool ( *pfnHandRead )( const utf8* pName ) = nullptr );
        /** @brief 모든 창을 곱해 넓히거나 좁힙니다(난이도 · 접근성). */
        void setScale( float32 scale ) { _scale = scale > 0.0f ? scale : 1.0f; }
        /** @brief 입력 지연 보정(초)입니다. 판정 전에 누른 시각에서 뺍니다. */
        void setOffset( float32 offset ) { _offset = offset; }

        TimingResult judge( float32 targetTime, float32 pressTime ) const;
        /** @brief 목표 @p targetTime 의 모든 창의 늦은 쪽이 닫히는 시각입니다. 놓침은 이 시각에 일어난 일이라, 여러 일을 시각 순으로 줄 세울 때 이 값을 키로 쓴다(갱신을 쪼갠 정도에 순서가 달라지지 않는다). */
        float32 computeExpiryTime( float32 targetTime ) const;
        /** @brief 목표가 지나 모든 창의 늦은 쪽이 닫혔는가입니다(놓침 처리). */
        bool hasExpired( float32 targetTime, float32 now ) const;
        /** @brief 창들의 이른 쪽 폭 가운데 가장 넓은 것입니다. 이보다 이르면 누름을 이 목표에 쓰지 않습니다. */
        float32                     getEarliestWidth() const;
        const vector<TimingWindow>& getWindows() const { return _listWindow; }

    private:
        vector<TimingWindow> _listWindow{};                    ///< 좁은 것부터
        Duration             _widestEarly{ Duration::zero() }; ///< 창들의 이른 폭 가운데 가장 넓은 것(`setWindows` 가 채운다 — 리듬 판은 노트마다 프레임마다 묻는다)
        Duration             _widestLate{ Duration::zero() };  ///< 창들의 늦은 폭 가운데 가장 넓은 것
        float32              _scale{ 1.0f };
        float32              _offset{ 0.0f };
    };
} // namespace sw
