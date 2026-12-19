/**
 * @file DataPath.h
 * @brief 데이터 파일만 값을 넣을 수 있는 에셋 경로 칸입니다(엔진 기본 에셋 · 시스템 설정 · 게임 설정의 경로).
 * @details 값의 기준은 데이터 파일이고 헤더는 형식만 갖는다. 그래서 이 형식은
 *          문자열 · 리터럴로 만들 수 없다 — `DataPath _shaderForwardLit{ "engine/shaders/…" }` 는 컴파일되지 않는다. 값은 리플렉션 데이터 읽기
 *          (`XMLSerializer` · `JSONSerializer` 가 부르는 텍스트 처리기, `SerializeContext` 의 "DataPath" 처리기)만 넣는다.
 *          저장 꼴은 정체성이다 — `guid:<32자>`(`AssetIndex::readReferenceText`). 종류를 가르지 않는 것만 `AssetRef<T>` 와 다르다. 에셋이 아닌 경로(팩 뿌리 폴더)는 경로 글이다.
 *          만든 직후의 칸은 "읽지 않음" 이다. 칸을 가진 구조체는 `PROPERTY( Required )` 로 두고, 읽기가 빠진 칸을 오류로 알린다
 *          (예: `EngineDefaultAssets::load`). 읽지 않은 칸을 쓰면(`get`) 모든 구성에서 멈춘다.
 *
 *          쓰는 법:
 *            PROPERTY( Required )
 *            DataPath _shaderToon;                                  // 헤더 — 값 없음
 *            <EngineDefaultAssets _shaderToon="guid:<32자>" />     // 데이터 — 값의 기준
 *            createPipelineState( assets._shaderToon.get() );       // 읽는 쪽
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    class SerializeContext;

    /**
     * @class DataPath
     * @brief 데이터 읽기만 채우는 에셋 경로(도메인으로 시작하는 에셋 id — `engine/shaders/toon.hlsl`)입니다.
     */
    class SW_API DataPath
    {
    public:
        /** @brief 읽지 않은 칸입니다. 값은 데이터 읽기만 넣는다. */
        DataPath()                = default;
        DataPath( const utf8* )   = delete;
        DataPath( const string& ) = delete;
        DataPath( string_view )   = delete;

        /** @brief 데이터가 값을 넣었으면 true 입니다. */
        [[nodiscard]] bool isSet() const { return _path.empty() == false; }
        /**
         * @brief 경로입니다. 읽지 않은 칸이면 모든 구성에서 멈춘다(`reportContractViolation`). 빈 문자열을 경로 대신 넘기지 않는다.
         * @details 단언 가로채기(`test::ScopedAssertCapture`)를 건 검사 구성 테스트에서만 멈추지 않고 빈 글을 돌려준다.
         */
        [[nodiscard]] const string& get() const
        {
            if ( isSet() == false )
                internal::reportContractViolation( "DataPath::get - the field was not read from data" );
            return _path;
        }
        [[nodiscard]] const utf8* c_str() const { return get().c_str(); }

        /** @brief 같은 경로인지 봅니다(읽지 않은 칸은 빈 문자열과 같다). */
        [[nodiscard]] bool operator==( string_view other ) const { return string_view( _path ) == other; }
        [[nodiscard]] bool operator!=( string_view other ) const { return string_view( _path ) != other; }

        /** @brief 리플렉션 텍스트 처리기("DataPath")를 직렬화 문맥에 등록합니다. 기본 문맥이 만들어질 때 한 번 부른다. */
        static void registerSerializeHandler( SerializeContext& context );

        /**
         * @brief 상태 코덱입니다(`StateIO::findStateValue` — 상태 칸 · 상태 구조체 안의 경로). 텍스트 처리기와 같은 저장 글(정체성)을 싣고 같은 풀기로 읽는다.
         * @details 형식 인자로 받아 이 헤더가 `StateIO.h` 를 끌지 않게 한다(`RTSUnitID` 와 같다). 풀 수 없는 글이면 읽기를 거절한다.
         */
        template <typename TStateIO>
        void serializeState( TStateIO& io )
        {
            string text = makeReferenceText();
            io.value( text );
            if ( io.isReading() )
                (void)io.check( assignReferenceText( text ) );
        }

    private:
        /** @brief 저장 글입니다 — 색인에 있으면 GUID 참조, 아니면 경로 글(`AssetIndex::makeIndexedReferenceText`). */
        [[nodiscard]] string makeReferenceText() const;
        /** @brief 저장 글을 풀어 넣습니다(`AssetIndex::readReferenceText`, 빈 글은 칸을 비운다). 풀 수 없으면 오류를 남기고 false 이며 값은 그대로다. */
        [[nodiscard]] bool assignReferenceText( string_view text );

    private:
        string _path;
    };
} // namespace sw
