/**
 * @file ReadResult.h
 * @brief 읽기 · 고치기의 바닥 형식 묶음입니다. 읽은 결과(`ReadResult`), 고친 결과(`ChangeResult`), 꼭 있어야 하는지(`Requirement`), 새 값에 읽고 통과해야 옮기는 읽기(`StagedRead`)를 둔다.
 * @details 넷 다 여러 층이 함께 쓰는 작은 형식이라 한 헤더에 둔다(언리얼 `CoreTypes.h` 처럼 바닥 형식을 묶는 자리).
 *          Core 에는 리플렉션(`ENUM()`)이 없어 열거는 평범한 enum 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /**
     * @brief 없어도 되는 것(파일 · 폴더 나열 · 설정 파일 · 도구 문서 · JSON 멤버 · XML 값 · 팩 항목 · 바이트 스냅숏)을 읽은 결과입니다. 층마다 따로 두던 셋짜리 결과를 이 하나로 씁니다.
     * @details 없는 것과 틀린 것을 가른다. 없으면 부르는 쪽이 필수인지 보고 정한다. 로그를 누가 남기는지는 읽는 함수의 설명이 정한다.
     *          형식에 `[[nodiscard]]` 를 붙여 결과를 버리면 컴파일러가 경고한다 — 버린 채 읽었다고 표시하면 깨진 파일을 이전 문서로 덮어쓴다.
     */
    enum class [[nodiscard]] ReadResult : uint8
    {
        Read = 0, ///< 읽었다
        Missing,  ///< 없다. 필수인지는 부르는 쪽이 정한다
        Invalid,  ///< 있는데 읽지 못했거나 틀렸다
    };

    /**
     * @brief 대상 하나를 고친 결과입니다(쿠킹의 오브젝트 고치기 · 묶음 리로드의 항목 · 카탈로그 표 편집 · 셀에 놓기). 읽은 결과는 `ReadResult`, 동작의 결과는 `ActionResult` 다.
     * @details "바뀐 것이 없다" 와 "바꾸지 못했다" 를 bool 하나로 내면 부르는 쪽이 거절을 못 본다.
     */
    enum class [[nodiscard]] ChangeResult : uint8
    {
        Unchanged = 0, ///< 바꿀 것이 없었다(이미 그 값이다)
        Changed,       ///< 바꿨다
        Failed,        ///< 바꾸지 못했다(거절 포함). 대상은 그대로이고 까닭은 고치는 쪽이 남긴다
    };

    /**
     * @brief 무엇이 꼭 있어야 하는지(서브시스템 칸 · RHI 장치 기능 · XML 속성 · JSON 멤버)입니다. 없을 때 무엇을 하는지는 쓰는 쪽이 정한다.
     * @details 직렬화 읽기도 따로 열거를 두지 않고 이것을 쓴다. 한 뜻의 열거가 둘이면 층 사이에 변환이 생긴다.
     *          읽기에서 `Optional` 은 넣어 둔 값(정의의 초기값)을 두고 성공이고, `Required` 는 `Xml.MissingRequired` · `JSON.MissingRequired` 오류다.
     */
    enum class Requirement : uint8
    {
        Required, ///< 없으면 실패다(서브시스템 바인딩 검사 · 장치를 만들지 않는다)
        Optional, ///< 없어도 된다(서브시스템은 `findSubsystem` 만, 장치 기능은 요구하는 자원 생성이 거절한다)
    };

    /**
     * @struct StagedRead
     * @brief 형식 있는 읽기를 새 값에 하고, 다 읽었을 때만 대상으로 옮깁니다.
     * @details 대상에 바로 읽으면 틀린 칸에서 멈출 때 앞 칸만 바뀐 값이 남고, 먼저 비우면 실패한 다시 읽기가 쓰던 값을 지운다.
     *          언리얼 재가져오기(reimport)가 실패하면 옛 에셋을 그대로 두는 것과 같은 꼴이다. 형식을 지운 칸(`void*`)에 읽는 층에는 대상 객체 대신 이 함수가 만든 새 값을 넘긴다.
     *          읽을 형식마다 주인이 달라 멤버로 붙일 곳이 없는 템플릿 하나라 정적 함수로 둔다.
     */
    struct SW_API StagedRead
    {
        /**
         * @brief @p fnRead 로 `T{}` 에 읽고, 참이면 @p outTarget 으로 옮깁니다. 거짓이면 @p outTarget 은 부르기 전 값 그대로입니다.
         * @param fnRead `bool( T& staged )`. 읽기 · 검사 · 읽은 뒤 단계를 모두 @p staged 에 한다.
         */
        template <typename T, typename TRead>
        [[nodiscard]] static bool into( T& outTarget, const TRead& fnRead )
        {
            static_assert( std::is_move_assignable_v<T>, "a staged read builds T{} and moves it into the target" );
            T staged{}; // 기본 생성은 형식 특성으로 묻지 않는다. 빈 값을 읽기에만 열려고 생성자를 private 으로 두고 `friend struct StagedRead;` 하는 형식(EngineDefaultAssets)이 있다
            if ( fnRead( staged ) == false )
                return false;
            outTarget = std::move( staged );
            return true;
        }
    };
} // namespace sw
