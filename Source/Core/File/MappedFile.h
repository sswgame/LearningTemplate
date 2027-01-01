/**
 * @file MappedFile.h
 * @brief 파일 전체를 읽기 전용으로 메모리에 비춘 소유자입니다.
 * @details 오래 쥐는 큰 파일(시스템 글꼴)을 힙 사본 대신 OS 파일 캐시로 본다 — DirectWrite · 크롬(Skia)이 시스템 글꼴을 여는 방식이고, 언리얼 `IMappedFileHandle` 과 같은 자리다.
 *          비춘 동안 다른 프로세스가 파일을 줄이면 그 쪽을 읽을 때 OS 가 접근 오류를 낸다. 그래서 프로그램이 다시 쓰는 파일(에셋 · 저장)에는 쓰지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"

namespace sw
{
    class DiskPath;

    /** @class MappedFile @brief 비춘 파일 하나입니다. 사라질 때 거둡니다. 옮길 수만 있고, 옮겨도 바이트 주소는 그대로입니다. */
    class SW_API MappedFile
    {
    public:
        /** @brief 아무것도 비추지 않은 값입니다. */
        MappedFile() = default;
        ~MappedFile();

        MappedFile( const MappedFile& )            = delete;
        MappedFile& operator=( const MappedFile& ) = delete;
        MappedFile( MappedFile&& other ) noexcept;
        MappedFile& operator=( MappedFile&& other ) noexcept;

        /** @brief @p path 를 엽니다. 없거나 비었거나 OS 가 거절하면 오류이고 이유는 로그에 남습니다. */
        [[nodiscard]] static expected<MappedFile> open( const DiskPath& path );

        /** @brief 파일 바이트입니다. 비추지 않았으면 빈 범위입니다. */
        span<const uint8> getBytes() const { return { _pBytes, _size }; }
        /** @brief 비춘 바이트의 쪽을 모두 만져 디스크에서 올립니다. 뒤에 읽는 스레드가 디스크를 기다리지 않게 워커가 부릅니다. 비추지 않았으면 아무것도 하지 않습니다. */
        void preload() const;

    private:
        const uint8* _pBytes{ nullptr };
        size_t       _size{ 0 };
    };
} // namespace sw
