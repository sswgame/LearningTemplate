/**
 * @file D3DInfoQueueUtil.h
 * @brief D3D11 · D3D12 디버그 레이어의 정보 큐를 비우는 한 길과, 호출이 돌려준 HRESULT 를 받는 두 길입니다(DX11, DX12 공유).
 * @details `HRESULT` 는 SDK 의 `long` 이라 `[[nodiscard]]` 를 붙일 수 없고, COM 메서드 선언도 고칠 수 없습니다. 그래서 결과는 `isHrSuccess`(이어 갈 수 있으면. 오류 로그 + false)와
 *          `requireHr`(이어 갈 수 없으면 멈춘다)로만 받습니다. 결과를 아예 받지 않은 호출은 형식으로 못 막으므로 호출하는 쪽이 지킵니다.
 *          두 API 의 큐(`ID3D11InfoQueue` · `ID3D12InfoQueue`)는 형식만 다르고 읽는 차례가 같습니다: 길이를 묻고, 그 크기로 받고, 끝에 비운다.
 *          어떤 메시지를 어떤 등급으로 남길지는 백엔드가 정합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/FatalFormat.h"
#include "Core/Log/Logger.h"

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

        /**
         * @brief HRESULT 가 성공인지 봅니다. 실패면 무엇이 실패했는지 오류로 남기고 false 입니다.
         * @details 장치 손실 코드(제거 · 리셋 · 멈춤)는 남기지 않고 false 만 돌려줍니다. 손실은 장치가 `IRHIDevice::reportDeviceLost` 한 입구로 알리고(Present · 펜스 · 제거 이유 질의가 잡는다),
         *          그 뒤 기록 중이던 호출마다 실패 줄을 남기면 원인 줄 하나가 결과 줄 수십에 묻힌다.
         * @param pWhat 실패한 호출 이름(예: `"CreateShaderResourceView"`)입니다.
         */
        [[nodiscard]] static bool isHrSuccess( HRESULT result, const utf8* pWhat )
        {
            if ( SUCCEEDED( result ) )
                return true;
            const bool bDeviceLost = result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET || result == DXGI_ERROR_DEVICE_HUNG;
            if ( bDeviceLost )
                return false;
            SW_LOG_ERROR_ID( "D3DInfoQueueUtil.FailedHRESULTX", "%# failed (HRESULT 0x%#)", pWhat, static_cast<uint32>( result ) );
            return false;
        }

        /** @brief HRESULT 가 실패면 이유와 함께 멈춥니다. 실패하면 이어 갈 수 없는 호출(명령 리스트 닫기 · 리셋)에 씁니다. */
        static void requireHr( HRESULT result, const utf8* pWhat )
        {
            if ( FAILED( result ) )
                FatalFormat::reportFatalError( "%# failed (HRESULT 0x%#)", pWhat, static_cast<uint32>( result ) );
        }
    };
} // namespace sw
#endif
