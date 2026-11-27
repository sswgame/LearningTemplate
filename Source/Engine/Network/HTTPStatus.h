/**
 * @file HTTPStatus.h
 * @brief HTTP 상태 코드의 이유 글(RFC 9110 15 절) 표입니다. 응답 상태 줄을 쓰는 서버(운영 끝점 `OpsHTTPEndpoint` · 게임 서버 HTTP `HTTPServerResponse`)가 함께 씁니다.
 */
#pragma once
#include "Core/Container/SortedTable.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief HTTP 상태 코드의 이유 글을 찾습니다. */
    struct HTTPStatus
    {
        /** @brief 표에 없는 코드의 이유 글입니다. 받는 쪽은 이유 글을 보지 않는다(RFC 9112 4 절). */
        static constexpr const utf8* kUnknownReasonPhrase = "Unknown";

        /** @brief 코드 → 이유 글입니다. makeSortedTable 이 코드 순으로 정렬하고 같은 코드 두 줄은 컴파일 오류다. */
        static constexpr auto kArrReasonPhrase = makeSortedTable<int32, const utf8*>( {
            {200,                              "OK"},
            {302,                           "Found"},
            {400,                     "Bad Request"},
            {401,                    "Unauthorized"},
            {403,                       "Forbidden"},
            {404,                       "Not Found"},
            {405,              "Method Not Allowed"},
            {410,                            "Gone"},
            {429,               "Too Many Requests"},
            {431, "Request Header Fields Too Large"},
            {500,           "Internal Server Error"},
            {503,             "Service Unavailable"},
        } );

        /** @brief @p status 의 이유 글입니다. 표에 없으면 `kUnknownReasonPhrase` 입니다. */
        [[nodiscard]] static constexpr const utf8* getReasonPhrase( int32 status )
        {
            const utf8* const* ppPhrase = kArrReasonPhrase.find( status );
            return ppPhrase != nullptr ? *ppPhrase : kUnknownReasonPhrase;
        }
    };
} // namespace sw
