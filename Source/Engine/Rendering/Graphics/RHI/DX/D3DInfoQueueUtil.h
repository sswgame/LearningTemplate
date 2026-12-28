/**
 * @file D3DInfoQueueUtil.h
 * @brief D3D11 · D3D12 디버그 레이어의 정보 큐를 비우는 한 길입니다(DX11, DX12 공유).
 * @details 두 API 의 큐(`ID3D11InfoQueue` · `ID3D12InfoQueue`)는 형식만 다르고 읽는 차례가 같습니다: 길이를 묻고, 그 크기로 받고, 끝에 비운다.
 *          어떤 메시지를 어떤 등급으로 남길지는 백엔드가 정합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EnginePlatformHeaders.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    struct D3DInfoQueueUtil
    {
        /**
         * @brief 쌓인 메시지를 차례대로 @p onMessage( const TMessage& ) 에 넘기고 큐를 비웁니다. 읽지 못한 메시지는 건너뜁니다.
         * @tparam TMessage 큐가 주는 메시지 형식입니다(`D3D11_MESSAGE` · `D3D12_MESSAGE`). 글은 부르는 동안만 살아 있습니다.
         */
        template <typename TMessage, typename TInfoQueue, typename FnMessage>
        static void flushMessages( TInfoQueue& infoQueue, FnMessage&& onMessage )
        {
            const uint64 messageCount = infoQueue.GetNumStoredMessages();
            for ( uint64 messageIndex = 0; messageIndex < messageCount; ++messageIndex )
            {
                SIZE_T messageLength{ 0 };
                infoQueue.GetMessage( messageIndex, nullptr, &messageLength );
                vector<uint8> bytes( messageLength );
                TMessage*     pMessage = reinterpret_cast<TMessage*>( bytes.data() );
                if ( SUCCEEDED( infoQueue.GetMessage( messageIndex, pMessage, &messageLength ) ) )
                    onMessage( *pMessage );
            }
            infoQueue.ClearStoredMessages();
        }
    };
} // namespace sw
#endif
