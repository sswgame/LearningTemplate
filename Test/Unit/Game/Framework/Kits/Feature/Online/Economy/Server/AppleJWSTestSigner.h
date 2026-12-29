/**
 * @file AppleJWSTestSigner.h
 * @brief 애플이 주는 서명 JWS(ES256, 머리의 `x5c` = 리프 · 중간 · 루트)를 실제 제공자로 만든 테스트 사슬로 서명합니다. 영수증 테스트 둘이 함께 쓴다.
 * @details 실패 경우도 진짜로 만든다. `_listX5cPEM` 에서 중간 인증서를 빼면 사슬이 끊기고, `_signingKeyPEM` 을 다른 키로 바꾸면 서명이 틀린다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Encoding/Base64Util.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw::test
{
    struct AppleJWSTestSigner
    {
        vector<string> _listChainPEM{};  ///< 리프, 중간, 루트(PEM)
        vector<string> _listX5cPEM{};    ///< 머리의 `x5c` 에 싣는 인증서. 처음에는 사슬 셋 그대로다
        string         _signingKeyPEM{}; ///< JWS 서명 키. 처음에는 리프 키다

        /** @brief 유효 기간 하루짜리 사슬을 만듭니다. OID 가 비어 있지 않으면 리프 · 중간 인증서에 그 표지 확장을 넣는다. */
        [[nodiscard]] bool make( INetSecurityProvider& security, string_view leafOid, string_view issuerOid )
        {
            if ( security.tryMakeTestCertificateChain( 1, leafOid, issuerOid, _listChainPEM, _signingKeyPEM ) == false || _listChainPEM.size() != 3 )
                return false;
            _listX5cPEM = _listChainPEM;
            return true;
        }

        const string& getRootPEM() const { return _listChainPEM[2]; }

        /** @brief 본문 @p payload 의 compact JWS 입니다. 서명하지 못하면 빈 글이다. */
        string makeJWS( INetSecurityProvider& security, string_view payload ) const
        {
            StringBuilder<constant::buffer::kMax4096> x5c;
            for ( size_t index = 0; index < _listX5cPEM.size(); ++index )
            {
                x5c.appendFormat( index == 0 ? "\"%#\"" : ",\"%#\"", extractPEMBody( _listX5cPEM[index] ) );
            }
            StringBuilder<constant::buffer::kMax4096> header;
            header.appendFormat( R"({"alg":"ES256","x5c":[%#]})", x5c.view() );
            StringBuilder<constant::buffer::kMax8192> signingInput;
            signingInput.appendFormat( "%#.%#", encodeURL( header.view() ), encodeURL( payload ) );
            vector<uint8> signature;
            if ( security.signData( NetSignatureAlgorithm::EcdsaP256Sha256, _signingKeyPEM, reinterpret_cast<const uint8*>( signingInput.view().data() ),
                                    static_cast<int32>( signingInput.view().size() ), signature ) == false )
                return {};
            StringBuilder<constant::buffer::kMax8192> compact;
            compact.appendFormat( "%#.%#", signingInput.view(), Base64Util::encode( signature.data(), signature.size(), Base64Util::Alphabet::URLSafe ) );
            return compact.toString();
        }

        /** @brief PEM 의 머리 · 꼬리 줄을 뗀 본문(표준 Base64 글)입니다. JWS 의 `x5c` 원소가 이 모양이다. */
        static string extractPEMBody( string_view pem )
        {
            string body;
            size_t position = 0;
            while ( position < pem.size() )
            {
                const size_t lineEnd = pem.find( '\n', position );
                const size_t end     = lineEnd == string_view::npos ? pem.size() : lineEnd;
                string_view  line    = pem.substr( position, end - position );
                position             = end + 1;
                if ( line.empty() == false && line.back() == '\r' )
                    line.remove_suffix( 1 );
                if ( StringUtil::startsWith( line, "-----" ) == false )
                    body.append( line );
            }
            return body;
        }

        static string encodeURL( string_view text ) { return Base64Util::encode( reinterpret_cast<const uint8*>( text.data() ), text.size(), Base64Util::Alphabet::URLSafe ); }
    };
} // namespace sw::test
