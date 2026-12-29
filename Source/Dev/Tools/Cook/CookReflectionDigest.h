/**
 * @file CookReflectionDigest.h
 * @brief 직렬화 형식 스냅숏입니다. 리플렉션 표의 지문에 쿠킹본 형식의 판을 접은 값이고, 씬 · 프리로드 목록 · 프리팹 · 내비메시처럼 리플렉션으로 읽거나 쓰는 쿠킹 작업의 설정 해시(`CookJobDesc::_settingsHash`)입니다.
 * @details 이 작업들의 코드 지문(`Config/Build/CookCodeInputs.json`)은 쿠커 파일만 본다. 리플렉션 · 직렬화 폴더를 통째로 넣었을 때는 주석 한 줄에도 씬 197 개를 모두 다시 구웠다.
 *          직렬화가 쿠킹본에 닿는 길은 이 값이 맡는다: 타입 표(칸 배치 · 기본값의 바이트 인코딩), 값 인코딩 판, 오브젝트 스키마 판, 저작 XML 판, 쿠킹본 머리 형식의 판.
 *          언리얼이 쿠커마다 DDC 판 GUID 와 커스텀 버전(`FCustomVersion`)을 키에 넣는 자리다. 배치를 바꾸면 그 형식의 판을 올린다(읽는 쪽이 다른 판을 거절하므로 올리지 않으면 읽기가 진다).
 *          실행 파일에 등록된 타입을 모두 접는다. 출력 하나가 쓴 형식만 접으려면 그 작업이 찾고 직렬화한 형식을 입력으로 기록해야 하는데, 작업이 기록하는 것은 에셋 읽기뿐이다(`CookJob`).
 *          씬이 읽는 데이터 에셋의 형식 · 코드가 붙이는 컴포넌트 · 없는 형식을 찾은 일까지 빠짐없이 알 길이 없어 좁히지 않는다. 그래서 타입 표가 다른 서버 실행 파일은 지문도 다르다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class TypeRegistry;
    struct FormatDesc;

    /** @struct CookReflectionDigest @brief 파일 머리말 참고. */
    REFLECT( DevReflect )
    struct CookReflectionDigest
    {
        REFLECT_BODY( DevReflect );
        /**
         * @brief @p registry 의 타입 · 프로퍼티 · 열거자와 타입마다의 기본 인스턴스 값의 지문에 쿠킹본 형식의 판(`foldFormats`)을 접은 값입니다. 이름순으로 늘어놓아 등록 순서(링크 순서)와 관계없다.
         * @details 쿠킹 결과를 정하는 표의 칸을 모두 든다 — 배치 해시(`TypeInfo::getSchemaLayoutHash`: 저작 칸의 이름 · 형식 · 상속), 옛 이름(읽기), 선언 기본값, 필수 · 열쇠(프리팹 합치기),
         *          에셋 경로 표시(프리로드 목록). 빠진 칸이 있으면 그 칸만 바꾼 빌드가 옛 쿠킹본을 다시 쓴다.
         *          파일에 없는 칸은 C++ 생성자의 값이 쿠킹본에 실리므로 컴포넌트 · 구조체 · 에셋 타입을 기본으로 만들어 저작 칸의 값을 접는다(언리얼 증분 쿠킹이
         *          클래스 스키마와 함께 CDO 를 접는 자리). 만들 수 없는 타입(추상 · 데이터로 놓을 수 없는 컴포넌트 · 기본 생성자 없음)은 데이터가 만들 일이 없어 배치 해시만이다.
         *          두 번 만들어 같은 값만 접는다 — 만들 때마다 다른 값(GUID · 런타임 id)이 쿠킹마다 키를 바꾸지 않게. 쿠킹 세션(`CookSession`)을 열기 전에 한 번 부른다.
         */
        static uint64 compute( const TypeRegistry& registry );

    private:
        /** @brief @p digest 에 형식 @p listFormat 마다의 표와 판을 차례로 접습니다. 판 하나만 달라도 값이 다르다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static uint64 foldFormats( uint64 digest, vector_reference<const FormatDesc> listFormat );
    };
} // namespace sw
