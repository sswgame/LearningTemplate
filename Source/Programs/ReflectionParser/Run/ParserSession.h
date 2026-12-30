/**
 * @file ParserSession.h
 * @brief 파서 실행 한 번이 들고 다니는 표 묶음입니다. `main` 이 소유하고 아래로 내려 줍니다.
 *
 * @details 싱글턴으로 두지 않습니다 — 표를 채우는 곳(`loadReflectBuiltins`)과 읽는 곳(AstVisitor · CodeGenerator · AnnotationLookup)이
 *          전역을 통해 이어지면 무엇이 언제 채워지는지가 호출 그래프에 드러나지 않습니다. 같은 이유로 `TypeNameMap::normalize` 를
 *          감싸는 자유 함수도 두지 않습니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    /**
     * @struct ParserSession
     * @brief 파서 실행 한 번 동안 살아 있는 표들입니다. 시작할 때 채우고 그 뒤로는 읽기만 합니다.
     */
    struct ParserSession
    {
        /** @brief 내장 표 TYPE 줄 하나의 런타임 등록 이름입니다(`ReflectBuiltins.gen.cpp` 의 primitive TypeAutoRegister 한 개). */
        struct BuiltinTypeRegistration
        {
            string         _canonical;
            string         _cppType;
            vector<string> _listAlias; ///< 런타임 레지스트리에 올릴 별칭(한정 이름 포함, 정규 이름 제외)
        };

        ParserConfig     _config;                ///< ParserConfig.json 에서 읽은 설정(clang 인자 · 코드젠 표식 · 규칙)
        TypeNameMap      _typeNameMap;           ///< clang 표기 → canonical
        ContainerTypeMap _containerTypeMap;      ///< 컨테이너 판별 규칙
        bool             _bModuleLocal{ false }; ///< `--module-local`: 대상의 타입이 모듈 경계를 넘지 않아 버스 본문 타입의 내보내기 검사를 하지 않는다(`DeclarationValidator`)
        bool             _bBelowEngine{ false }; ///< `--below-engine`: Engine 아래 층 타깃이라 생성 코드가 Engine 헤더 · 고정 배치 스키마를 쓰지 않는다(`CodeGenerator`)

        /**
         * @brief 파서에 컴파일된 내장 표(`Core/ReflectionSchema/ReflectBuiltins.xxx`)로 이름 · 컨테이너 표를 새로 짓습니다(정의는 `ParserSession.cpp`).
         * @details 이름 표의 떼어 낼 수식어는 읽어 둔 `_config` 에서 받는다. 표의 칸 규칙은 파서 빌드가 `static_assert` 로 봐 실행 중에는 실패하지 않는다.
         */
        void loadReflectBuiltins();
        /**
         * @brief 내장 표의 TYPE 줄을 적힌 차례대로 등록 이름으로 돌려줍니다. 글로 옮기는 일은 Emit(`BuiltinTypeGenerator::makeReflectBuiltinsText`)이 한다.
         * @details 표가 이 TU 에 컴파일돼 있어 읽기는 여기 두고, 파싱 쪽(TypeMap)이 방출(Emit)을 보지 않게 글 만들기와 나눴다(언리얼 UHT 의 파싱 · 출력 분리).
         */
        static vector<BuiltinTypeRegistration> collectBuiltinTypeRegistrations();
    };
} // namespace sw
