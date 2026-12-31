/**
 * @file RenderShowFlags.h
 * @brief 렌더 기능을 항목별로 끄는 표시 플래그입니다(언리얼 `ShowFlag.*` 콘솔 변수 자리). 항목은 `RenderShowFlags.cpp` 의 표 한 줄이고 실행 인자 · 콘솔 · 시나리오 · 씬 뷰 도구 모음이 그 표를 읽는다.
 * @details 셰이더에 플래그가 없다. 게임 스레드가 다 지은 주 패킷을 "그 기능이 없는 장면" 의 값으로 고치므로 다시 쿠킹하지 않고 다음 프레임부터 바뀐다.
 *          빛 버퍼를 뷰들이 나눠 쓰므로 주 렌더러의 모든 뷰(씬 뷰 · 게임 뷰 · 추가 뷰)에 함께 걸린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    struct RenderFramePacket;
    struct RenderPassTypeInfo;

    /** @brief 표시 플래그의 목록과 켬 · 끔입니다. 상태는 전역 변수 `gv_hiddenShowFlags`(끈 항목 이름을 쉼표로 이은 글) 하나입니다. */
    struct SW_DEV_TOOLS_API RenderShowFlags
    {
        /** @brief 항목 수입니다. */
        static uint32 getCount();
        /** @brief 항목 @p index 의 이름입니다(변수에 적는 이름과 도구 모음에 보이는 이름이 같다). */
        static const utf8* getName( uint32 index );
        /** @brief 꺼진 항목의 비트(1 << 항목 번호)입니다. 어느 스레드에서나 부른다. 표에 없는 이름은 한 번 오류로 알린다. */
        static uint32 parseHiddenMask();
        /** @brief 항목 @p index 를 켜거나 끕니다. */
        static void setShown( uint32 index, bool bShown );

        /** @brief 꺼진 항목이 그릴 값을 @p inoutPacket 에서 뺍니다(`IRenderFrameSink::onPacketBuilt`). */
        static void applyToPacket( RenderFramePacket& inoutPacket );
        /** @brief 꺼진 항목이 패스 종류 @p type 을 빼면 true 입니다(`IRenderFrameSink::onPassSelected`). */
        static bool isPassHidden( const RenderPassTypeInfo& type );
    };
} // namespace sw
