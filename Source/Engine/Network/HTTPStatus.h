/**
 * @file HTTPStatus.h
 * @brief HTTP 상태 코드의 이유 글(RFC 9110 15 절) 표입니다. 응답 상태 줄을 쓰는 `HTTPServerResponse`(HTTP 서버 · 운영 엔드포인트)가 씁니다.
 */
#pragma once
#include "Core/Container/map.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief HTTP 상태 코드의 이유 글을 찾습니다. */
    struct HTTPStatus
    {
        /** @brief 표에 없는 코드의 이유 글입니다. 받는 쪽은 이유 글을 보지 않는다(RFC 9112 4 절). */
        static constexpr const utf8* kUnknownReasonPhrase = "Unknown";

        /** @brief @p status 의 이유 글입니다. 표에 없으면 `kUnknownReasonPhrase` 입니다. */
        [[nodiscard]] static const utf8* getReasonPhrase( int32 status )
        {
            // 같은 코드 두 줄은 첫 호출에 단언한다(맵 초기화 리스트의 겹침 검사).
            static const map<int32, const utf8*> s_mapReasonPhrase{
                {200,                              "OK"},
                {302,                           "Found"},
                {400,                     "Bad Request"},
                {401,                    "Unauthorized"},
                {403,                       "Forbidden"},
                {404,                       "Not Found"},
                {405,              "Method Not Allowed"},
                {408,                 "Request Timeout"},
                {410,                            "Gone"},
                {413,               "Content Too Large"},
                {429,               "Too Many Requests"},
                {431, "Request Header Fields Too Large"},
                {500,           "Internal Server Error"},
                {503,             "Service Unavailable"},
            };
            const auto iter = s_mapReasonPhrase.find( status );
            return iter != s_mapReasonPhrase.end() ? iter->second : kUnknownReasonPhrase;
        }
    };
} // namespace sw
