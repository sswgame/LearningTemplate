/**
 * @file WebPackChunkSource.cpp
 * @brief 웹의 청크 받기입니다. 페이지 옆 `Packs/chunks/<팩>` 을 fetch 해 가상 파일 시스템의 팩 폴더 `chunks/` 에 쓴다(`IPackChunkSource::createPlatformSource` 의 웹 구현, Emscripten fetch — 링크 `-sFETCH=1`).
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/Pack/PackChunkLoader.h"
#include "Engine/Data/Content/Pack/PackChunkManifest.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

#include <cstring>
#include <emscripten/fetch.h>

namespace sw
{
    namespace
    {
        /** @brief 받기 하나의 문맥입니다 — fetch 의 사용자 값이고 콜백이 지운다. */
        struct WebPackChunkRequest
        {
            string                     _url;
            PackChunkPackFile          _pack; ///< 받은 바이트를 견줄 크기 · 내용 해시
            AbsolutePath               _localPath;
            PackChunkFetchDoneDelegate _onDone;
        };

        /** @brief 웹 받기입니다. 콜백은 받기를 건 스레드(게임 루프가 도는 브라우저 메인 스레드)의 이벤트 루프에서 온다. */
        class WebPackChunkSource final : public IPackChunkSource
        {
        public:
            /** @brief 페이지 기준 팩 자리입니다 — 웹 패키지(`Scripts/packaging/build_package.py`)가 미룬 청크를 이 폴더의 `chunks/` 에 둔다. */
            static constexpr const utf8* kRemoteFolder = "Packs/";

            void fetch( const PackChunkPackFile& pack, const AbsolutePath& localPath, PackChunkFetchDoneDelegate onDone ) override
            {
                StringBuilder<constant::buffer::kMax256> url;
                url.appendFormat( "%#%#/%#", kRemoteFolder, PackFolderLayout::kChunkFolder, pack._fileName );
                // 소유는 콜백(finish)이 userData 로 돌려받는다 — 받기가 끝날 때까지 맨 포인터로 넘긴다.
                WebPackChunkRequest* const pRequest = make_unique<WebPackChunkRequest>.createWith( [&]( void* pMemory )
                { return sw_placement_new( pMemory ) WebPackChunkRequest{ url.toString(), pack, localPath, std::move( onDone ) }; } )
                                                          .release();
                emscripten_fetch_attr_t    attributes;
                emscripten_fetch_attr_init( &attributes );
                std::strcpy( attributes.requestMethod, "GET" );
                attributes.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
                attributes.userData   = pRequest;
                attributes.onsuccess  = &WebPackChunkSource::onSuccess;
                attributes.onerror    = &WebPackChunkSource::onError;
                (void)emscripten_fetch( &attributes, pRequest->_url.c_str() );
            }

        private:
            static void finish( emscripten_fetch_t* pFetch, bool bOk )
            {
                const unique_ptr<WebPackChunkRequest> pRequest( static_cast<WebPackChunkRequest*>( pFetch->userData ) );
                emscripten_fetch_close( pFetch );
                pRequest->_onDone( pRequest->_pack, bOk );
            }

            static void onSuccess( emscripten_fetch_t* pFetch )
            {
                const WebPackChunkRequest& request = *static_cast<const WebPackChunkRequest*>( pFetch->userData );
                const uint8* const         pBytes  = reinterpret_cast<const uint8*>( pFetch->data );
                const uint64               size    = static_cast<uint64>( pFetch->numBytes );
                // 목록과 다른 바이트는 디스크에 두지 않는다. SHA-256 은 GameFramework 가 공개한 제공자로 센다 — 없으면 받기를 진 것으로 본다(견주지 않고 쓰지 않는다).
                INetSecurityProvider* const pProvider = engine::EngineScopeUtil::findSubsystem<INetSecurityProvider>();
                if ( pProvider == nullptr )
                    SW_LOG_ERROR_ID( "WebPackChunkSource.NoDigestProvider", "Chunk pack '%#' was fetched but no INetSecurityProvider is published to check it", request._url );
                if ( pProvider == nullptr || request._pack.matchesBytes( *pProvider, pBytes, size, request._url ) == false )
                {
                    finish( pFetch, false );
                    return;
                }
                const bool bWritten = FileUtil::writeFile( request._localPath, { pBytes, static_cast<size_t>( size ) } ).has_value();
                if ( bWritten == false )
                    SW_LOG_ERROR_ID( "WebPackChunkSource.WriteFailed", "Chunk pack '%#' was fetched but could not be written to %#", request._url, request._localPath.str() );
                finish( pFetch, bWritten );
            }

            static void onError( emscripten_fetch_t* pFetch )
            {
                const WebPackChunkRequest& request = *static_cast<const WebPackChunkRequest*>( pFetch->userData );
                SW_LOG_ERROR_ID( "WebPackChunkSource.FetchFailed", "Chunk pack '%#' could not be fetched (HTTP %#)", request._url, static_cast<uint32>( pFetch->status ) );
                finish( pFetch, false );
            }
        };
    } // namespace

    unique_ptr<IPackChunkSource> IPackChunkSource::createPlatformSource()
    {
        return make_unique<WebPackChunkSource>();
    }
} // namespace sw
