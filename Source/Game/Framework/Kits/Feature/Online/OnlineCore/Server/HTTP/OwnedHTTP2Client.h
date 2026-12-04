/**
 * @file OwnedHTTP2Client.h
 * @brief HTTP/2 를 쓰는 외부 서비스 제공자(APNs)의 HTTP 클라이언트 묶음입니다. 소유 · TLS 등록 규칙은 HTTP/1.1 과 같은 `OwnedClient` 이고, TLS 컨텍스트가 `h2` 를 협상하며 평문 주소를 거절합니다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/HTTP2Client.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

namespace sw
{
    using OwnedHTTP2Client = OwnedClient<HTTP2Client>;
} // namespace sw
