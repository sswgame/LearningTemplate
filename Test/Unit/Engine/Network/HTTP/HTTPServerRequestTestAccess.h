/**
 * @file HTTPServerRequestTestAccess.h
 * @brief 테스트가 `HTTPServerRequest` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Network/HTTP/HTTPMessageParser.h"

#if defined( SW_SHIPPING )
    #error "HTTPServerRequestTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct HTTPServerRequestTestAccess @brief `HTTPServerRequest` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HTTPServerRequestTestAccess
    {
        static string_view getBodyText( const HTTPServerRequest& self ) { return self._bodyBytes.view(); }
    };
} // namespace sw
