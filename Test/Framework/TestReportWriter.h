/**
 * @file TestReportWriter.h
 * @brief 테스트 보고 JSON 하나의 공통 형식과 그 쓰기 입구입니다. 단위 테스트 실행기 · 시나리오 단계 · 시나리오 부모(백엔드마다 자식) · 행 감시가 모두 이것으로 쓴다.
 * @details 모양은 `{ "schemaVersion": 0, "type": "<종류>", "run": { 종류별 실행 정보 }, "items": [ { 공통 칸 + 종류별 덧붙임 칸 } ] }` 다.
 *          항목의 공통 칸은 `name` · `result` · `failureType` · `reason` · `milliseconds` · `failures[]` 이고, 그 뒤에 종류별 칸이 온다(단위: 파일 · 줄 · 회차 · 격리, 시나리오: 단계 · 골든 · 기록 …).
 *          키 이름은 `Config/Dev/AutomationReportKeys.json` 이 정본이다(C++ `AutomationReportKey::k…`, 파이썬 `ReportKey.…` 와 읽기 입구 `read_test_report`).
 *          상용 엔진 비교: 언리얼 Automation 보고(index.json)는 실행 머리 + `tests[]` 항목 하나의 모양으로 단위 · 기능 테스트를 함께 담고, GoogleTest JSON 출력도
 *          머리 + `testsuites[].testsuite[]` 의 같은 항목 칸(name · result · time · failures)이다. 종류마다 보고 모양이 갈리면 읽는 도구가 종류마다 따로 읽어야 해서 그 모양을 빌린다.
 *          쓰기는 `JSONWriter` 위에서 하므로 고정 버퍼(행 감시, 할당 없음)와 문자열 둘 다 된다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    class JSONWriter;

    /**
     * @brief 보고의 종류(`type`)입니다. 멤버마다 보고에 적는 이름을 든다. 읽는 도구가 이것으로 `run` · 항목의 덧붙임 칸을 가른다.
     * @details 종류는 이 이름을 고르는 데만 쓰여 서수 열거를 두지 않는다 — 종류를 더할 때 고치는 곳은 멤버 한 줄이고, 쓰는 쪽은 멤버를 가리킨다(`&TestReportTypes::_pScenario`).
     */
    struct TestReportTypes
    {
        const utf8* _pUnitTest{ "UnitTest" };             ///< `App --test` 실행 하나(항목 = 케이스)
        const utf8* _pScenario{ "Scenario" };             ///< 시나리오 단계 하나(항목 하나 = 그 시나리오). 행 감시 보고도 이 종류다
        const utf8* _pScenarioParent{ "ScenarioParent" }; ///< 백엔드마다 자식을 띄운 부모(항목 = 백엔드 자식)
    };
    using TestReportType = const utf8* TestReportTypes::*;

    /**
     * @class TestReportWriter
     * @brief 보고 하나를 @p writer 에 씁니다. 차례는 생성(머리 · `run` 열기) → `run` 칸 → `beginItems` → (`beginItem` → 덧붙임 칸 → `endItem`)* → `finish` 다.
     * @details `run` 칸과 덧붙임 칸은 부르는 쪽이 `getWriter()` 로 바로 쓴다(키는 `AutomationReportKey`).
     */
    class SW_API TestReportWriter
    {
    public:
        /**
         * @struct Item
         * @brief 항목 하나의 공통 칸입니다. 글은 빌려 쓴다(행 감시는 고정 배열을 그대로 넘긴다 — 할당하지 않는다).
         */
        struct Item
        {
            string_view           _name{};
            string_view           _result{};      ///< 종류의 결과 이름(Passed · Failed · Skipped · TimedOut …)
            string_view           _failureType{}; ///< 실패 종류 이름(통과 · 건너뜀이면 빈 글)
            string_view           _reason{};      ///< 건너뛴 까닭 · 실패 한 줄(없으면 빈 글)
            uint64                _milliseconds{ 0 };
            const vector<string>* _pListFailure{ nullptr }; ///< 실패 글(없으면 `[]`)
        };

        /** @brief 보고 형식의 판입니다. 저장소 규칙대로 0 에 두고 칸을 바로 바꾼다 — 읽는 도구는 `type` · `items` 가 없는 옛 보고를 "다시 돌려라" 로 알린다. */
        static constexpr uint32 kReportSchemaVersion = 0;

        TestReportWriter( JSONWriter& writer, TestReportType type );
        TestReportWriter( const TestReportWriter& )            = delete;
        TestReportWriter& operator=( const TestReportWriter& ) = delete;

        /** @brief 종류 @p type 가 보고에 적는 이름입니다. */
        static const utf8* getTypeName( TestReportType type );

        JSONWriter& getWriter() { return _writer; }
        /** @brief `run` 을 닫고 `items` 배열을 엽니다. */
        void beginItems();
        /** @brief 항목 하나를 열고 공통 칸을 씁니다. 덧붙임 칸을 쓴 뒤 `endItem` 으로 닫는다. */
        void beginItem( const Item& item );
        void endItem();
        /** @brief `items` 와 뿌리를 닫습니다. */
        void finish();

    private:
        JSONWriter& _writer;
    };
} // namespace sw
