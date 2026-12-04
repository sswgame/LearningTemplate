/**
 * @file CompressionCodecKind.h
 * @brief 압축 코덱의 식별자입니다. 코덱을 고르기만 하는 쪽(아카이브의 기본 인자 등)이 코덱 인터페이스(`ICompressionCodec.h`) 없이 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @enum CompressionCodecKind
     * @brief 지원하는 압축 코덱의 식별자입니다.
     * @details 스트림 헤더(`CompressionStream`) · 팩 헤더(`PackHeader::_compressionType`) · 네트워크 봉투 · 로컬 슬롯 봉투가 이 값을 그대로 디스크 · 와이어에 쓴다.
     *          새 코덱은 목록(`CompressionCodecKindList.xxx`) 뒤에 덧붙인다. 유니티도 압축 종류 하나(`CompressionType`)를 번들 · 빌드가 같이 쓴다.
     *          Core 열거라 `ENUM()` 을 붙일 수 없다. 데이터(PackConfig `_codec`)가 이름으로 읽도록 Engine 이 같은 목록으로 리플렉션에 등록한다(`EnumInfo.cpp`).
     */
    enum class CompressionCodecKind : uint8
    {
#define SW_COMPRESSION_CODEC_KIND( Name, Value ) Name = ( Value ),
#include "Foundation/Compression/CompressionCodecKindList.xxx"
#undef SW_COMPRESSION_CODEC_KIND
    };
} // namespace sw
