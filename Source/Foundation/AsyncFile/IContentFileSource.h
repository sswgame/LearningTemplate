/**
 * @file IContentFileSource.h
 * @brief 콘텐츠(팩 · 낱개 에셋)를 읽는 자리입니다. 실제 파일 경로를 가정하지 않습니다.
 * @details Android 는 팩이 APK 안이라 경로로 열리지 않습니다(웹의 팩은 가상 파일 시스템에 있어 경로로 열립니다). 자리가 없으면 `#if` 가 `AssetIO` · `PackReader` 로 번진다.
 *          언리얼 `IPlatformFile` 체인 · Godot `FileAccess` + `PackedData` 와 같은 자리다(기억). 콘텐츠만 여기를 지난다 — 사용자 저장 · 로그 · 개발 도구는 `FileUtil` 그대로다(웹 OPFS · 앱 전용 폴더가 경로로 보인다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ByteRange;

    /** @brief 콘텐츠를 읽는 쪽의 계약입니다. 경로는 이 소스가 뜻을 정하는 글이고, 구현은 여러 스레드가 동시에 불러도 됩니다. */
    class IContentFileSource
    {
    public:
        virtual ~IContentFileSource() = default;

        /** @brief 구간 읽기용으로 엽니다. 없으면 `isValid() == false` 입니다. */
        [[nodiscard]] virtual AsyncFileHandle open( const DiskPath& path ) const = 0;
        /** @brief 파일이 있으면 true 입니다(폴더는 아니다). */
        [[nodiscard]] virtual bool isFile( const DiskPath& path ) const = 0;
        /** @brief 폴더가 있으면 true 입니다. */
        [[nodiscard]] virtual bool isFolder( const DiskPath& path ) const = 0;
        /** @brief 폴더 바로 아래 파일의 경로를 모읍니다(뒤에 덧붙인다). 읽지 못하면 false 입니다. */
        [[nodiscard]] virtual bool collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const = 0;
        /**
         * @brief 파일의 @p range 를 바이트로 동기로 읽습니다(전체는 `ByteRange::whole()`). 구간이 파일 끝을 넘으면 false 입니다(`ByteRange::tryResolveSize`).
         * @details 전체와 구간을 한 입구로 받는다. 구간 판정이 구현 한 곳에 있어 부르는 쪽(`AssetIO`)이 열기 · 위치 지정 읽기를 따로 짜지 않는다.
         */
        [[nodiscard]] virtual bool readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const = 0;
        /**
         * @brief 파일의 @p range 를 @p io 로 비동기로 읽습니다(전체는 `ByteRange::whole()`, 텍스처 밉 범위는 `TextureMipLayout` 의 구간). 구간이 파일 끝을 넘으면 `OutOfRange` 로 끝난다.
         * @details 열기가 부른 스레드를 막지 않는 길이 있으면 그 길로 간다. 전체와 구간을 한 입구로 받아 구현마다 두 벌을 두지 않는다(언리얼 `IAsyncReadFileHandle::ReadRequest( Offset, BytesToRead )` 자리).
         *          @p onComplete 는 값으로 받아 `io` 까지 옮긴다 — `const&` 로 받아 넘기면 요청마다 델리게이트 복사가 한 번 더 든다.
         */
        virtual AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const = 0;
    };

    /** @brief 실제 파일 시스템입니다. 데스크톱 · 웹(가상 파일 시스템)의 콘텐츠 소스이고 `FileUtil` 그대로입니다. */
    class SW_API DiskContentFileSource final : public IContentFileSource
    {
    public:
        AsyncFileHandle open( const DiskPath& path ) const override;
        bool            isFile( const DiskPath& path ) const override;
        bool            isFolder( const DiskPath& path ) const override;
        bool            collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const override;
        bool            readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const override;
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const override;
    };

    /**
     * @brief 메모리에 든 파일들입니다. 테스트가 경로로 열리지 않는 소스(APK)를 흉내 낼 때 씁니다.
     * @details 채우기(`addFile`)는 소스를 걸기 전에 끝낸다 — 건 뒤에는 읽기만 하므로 잠금이 없다. 경로는 형식 경로(구분자 `/`)이고 대소문자는 가린다.
     */
    REFLECT( DevReflect )
    class SW_API MemoryContentFileSource final : public IContentFileSource
    {
    public:
        REFLECT_BODY( DevReflect );
        MemoryContentFileSource();

        AsyncFileHandle open( const DiskPath& path ) const override;
        bool            isFile( const DiskPath& path ) const override;
        bool            isFolder( const DiskPath& path ) const override;
        bool            collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const override;
        bool            readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const override;
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const override;

    private:
        PROPERTY( NoSave )
        map<DiskPath, shared_ptr<const vector<uint8>>> _mapFile; ///< 경로 글 순서라 나열이 실행마다 같다
    };
} // namespace sw
