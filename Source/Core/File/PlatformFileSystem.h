/**
 * @file PlatformFileSystem.h
 * @brief 파일 시스템 OS 원시 연산(질의 · 폴더 · 지우기 · 복사 · 시각 · 경로 해석 · 나열)의 선언입니다. **`FileUtil` · `FileWritePolicy` 의 구현과 플랫폼 구현(`File/Windows` ·
 *        `File/Linux` 의 `*FileSystem.cpp`)만 include 합니다** - 호출하는 쪽은 `FileUtil` 입니다.
 * @details 헤더가 있는 이유는 세 번역 단위(공용 · Windows · Linux)가 시그니처를 맞추기 위해서일 뿐이다. 경로 규칙 · 로그 · 쓰기 정책(`FileWritePolicy`) · 캐시 알림은 `FileUtil` 쪽에 있으므로
 *          이 층을 바로 부르면 그것들을 건너뛴다. `std::filesystem` 은 쓰지 않는다 - 한 층에 오류 모델 · UTF-16 변환이 둘이 되지 않게 Win32 · POSIX 네이티브 한 곳이다.
 *          경로는 UTF-8 이고 구분자는 `/` · `\` 모두 받는다. 실패는 `bool` 이며 이유는 `describeLastError` 가 문장으로 준다. 이 층은 로그를 쓰지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Path/PathRules.h"

namespace sw
{
    struct HeldFolder;

    /**
     * @struct PlatformFileSystem
     * @brief 파일 시스템 OS 원시 연산 모음입니다.
     */
    struct PlatformFileSystem
    {
        /** @brief 경로가 가리키는 것의 종류입니다(링크는 따라간 결과). */
        enum class FileKind : uint8
        {
            File,
            Folder,
            Other,
        };

        /** @brief `queryStatus` 의 결과입니다. 시각은 1601-01-01 기원 100 ns 눈금(Windows FILETIME)으로 플랫폼이 같다. */
        struct FileStatus
        {
            FileKind _kind{ FileKind::Other };
            uint64   _size{ 0 };
            int64    _writeTicks{ 0 };
            bool     _bReadOnly{ false }; ///< 쓰기 권한이 없다(Windows 읽기 전용 속성, POSIX 소유자 쓰기 비트 없음)
            bool     _bLink{ false };     ///< 경로 자체가 링크(심볼릭 링크 · Windows 정션)다. 나머지 필드는 가리키는 쪽의 것이다
        };

        /**
         * @brief `forEachChild` 의 콜백입니다. @p name 은 폴더 안의 이름이고 @p status 는 그 항목의 상태(링크는 가리키는 쪽, `_bLink` 는 항목 자체)입니다. false 를 돌려주면 멈춥니다.
         * @details 크기 · 시각 · 파일의 `_bReadOnly` 는 나열이 함께 준 값이라 파일마다 다시 묻지 않는다(언리얼 `IterateDirectoryStat`). 폴더의 크기 · 시각과 `_bReadOnly` 는 채우지 않는다.
         */
        using ChildVisitFn = bool ( * )( void* pContext, string_view name, const FileStatus& status );

        /** @brief 이 플랫폼의 경로 비교가 대소문자를 가리지 않으면 true 입니다(Windows). */
        static constexpr bool kPathsAreCaseInsensitive = PathRules::kPathsAreCaseInsensitive; // 규칙 몸통은 Path 층에 하나다
        /** @brief 이 플랫폼의 경로 구분자입니다(Windows `\`, POSIX `/`). */
        static constexpr utf8 kNativeSeparator = PathRules::kNativeSeparator;
        /** @brief `createChildFile` 의 기본 권한입니다(POSIX 0666, umask 가 깎는다). */
        static constexpr uint32 kDefaultFileMode = 0666;
        /** @brief `createChildFile` 의 소유자만 권한입니다(POSIX 0600). 비밀 파일이다. */
        static constexpr uint32 kOwnerOnlyFileMode = 0600;

        /** @brief @p path 가 가리키는 것을 묻습니다(링크는 따라간다). 없거나 못 읽으면 false 입니다. */
        [[nodiscard]] static bool queryStatus( string_view path, FileStatus& outStatus );

        // 아래 `*Child*` 연산은 연 폴더(`HeldFolder`) 안의 이름 하나만 받는다. POSIX 는 서술자 기준(`openat` · `renameat` · `unlinkat`, 링크는 `O_NOFOLLOW`)이고,
        // Windows 는 실제 자리 아래 이름을 링크 자체로 연 뒤 그 핸들의 자리(`GetFinalPathNameByHandleW`)가 그 폴더인지 보고 그 핸들로 바꾼다(Win32 에 `openat` 이 없다).

        /** @brief 폴더 @p path 를 엽니다. 경로의 링크는 따라간다(연 폴더의 실제 자리를 판정한다). 실패하면 false 이고 @p outFolder 는 열지 않은 채다. */
        [[nodiscard]] static bool openHeldFolder( string_view path, HeldFolder& outFolder );
        /** @brief @p parent 안의 폴더 @p name 을 엽니다. @p name 이 링크면 열지 않는다(POSIX `O_NOFOLLOW`, Windows 재분석 지점 거절). */
        [[nodiscard]] static bool openHeldChildFolder( const HeldFolder& parent, string_view name, HeldFolder& outFolder );
        /** @brief 연 폴더를 닫습니다. 열지 않은 것은 그대로 둔다. */
        static void closeHeldFolder( HeldFolder& folder );
        /** @brief @p parent 안에 폴더 @p name 을 만듭니다. 이 호출이 만들었을 때만 true 입니다. */
        [[nodiscard]] static bool createChildFolder( const HeldFolder& parent, string_view name );
        /**
         * @brief @p parent 안에 없던 파일 @p name 을 만들어 쓰기로 엽니다. 이미 있으면(링크 포함) 진다. @p posixMode 는 POSIX 권한이다(umask 가 깎는다, Windows 는 무시).
         * @return 연 파일입니다. 실패하면 nullptr 입니다.
         */
        [[nodiscard]] static FILE* createChildFile( const HeldFolder& parent, string_view name, uint32 posixMode );
        /** @brief @p parent 안의 파일 @p name 을 덧붙이기로 엽니다(없으면 만든다). @p name 이 링크면 열지 않는다. */
        [[nodiscard]] static FILE* openChildForAppend( const HeldFolder& parent, string_view name );
        /**
         * @brief @p fromParent 안의 @p fromName 을 @p toParent 안의 @p toName 으로 옮깁니다. 링크는 링크 자체를 옮긴다. 같은 볼륨 안에서만 된다.
         * @param bReplace false 면 대상이 있을 때 진다(있는지 확인과 옮기기가 OS 호출 하나다). true 면 대상을 바꿔 끼운다(누가 대상을 열고 있어도, POSIX 이름 바꾸기 의미).
         */
        [[nodiscard]] static bool renameChild( const HeldFolder& fromParent, string_view fromName, const HeldFolder& toParent, string_view toName, bool bReplace );
        /** @brief @p parent 안의 파일 · 링크 · 빈 폴더 @p name 하나를 지웁니다(링크는 링크만). Windows 도 읽기 전용 속성을 무시하고 지운다. */
        [[nodiscard]] static bool removeChild( const HeldFolder& parent, string_view name );
        /** @brief @p parent 안의 @p name 을 묻습니다. 항목이 있으면(끊어진 링크 포함) true 입니다. 종류 · 크기는 따라간 쪽이고 `_bLink` 는 항목 자체다. */
        [[nodiscard]] static bool queryChildStatus( const HeldFolder& parent, string_view name, FileStatus& outStatus );
        /** @brief 연 폴더 바로 아래 항목마다 @p visit 를 부릅니다(`forEachChild` 와 같은 계약). */
        [[nodiscard]] static bool forEachHeldChild( const HeldFolder& folder, ChildVisitFn visit, void* pContext );
        /** @brief 연 폴더의 항목(만들기 · 이름 바꾸기)을 저장 장치까지 내립니다. Windows 는 할 일이 없어 true 다. */
        [[nodiscard]] static bool flushHeldFolder( const HeldFolder& folder );
        /**
         * @brief 파일 @p source 를 @p parent 안의 없던 이름 @p name 으로 복사합니다. 이미 있으면(링크 포함) 진다. 바꿔 끼우기는 부른 쪽이 `renameChild` 로 한다.
         * @details POSIX 는 원본 권한 비트를 옮기고, Windows 는 `CopyFileW` 처럼 속성 · 쓰기 시각도 옮긴다.
         */
        [[nodiscard]] static bool copyFileToChild( string_view source, const HeldFolder& parent, string_view name );
        /** @brief 쓰기 권한을 켜거나 끕니다(Windows 읽기 전용 속성, POSIX 쓰기 비트 셋). */
        [[nodiscard]] static bool setWritable( string_view path, bool bWritable );
        /** @brief 파일 수정 시각을 1601 기원 100 ns 눈금으로 정합니다(링크는 따라가 대상의 시각을 바꾼다). */
        [[nodiscard]] static bool setWriteTicks( string_view path, int64 ticks );
        /** @brief 지금의 파일 시각입니다(`FileStatus::_writeTicks` 와 같은 눈금). */
        [[nodiscard]] static int64 getNowTicks();
        /** @brief 절대 경로로 만듭니다(`.` · `..` 를 정리한다, 파일이 없어도 된다). 구분자는 `/` 입니다. */
        [[nodiscard]] static bool makeAbsolute( string_view path, string& outResult );
        /** @brief 실제 경로를 만듭니다(링크 · 짧은 이름을 푼다). 경로가 없으면 false 입니다. 구분자는 `/` 입니다. */
        [[nodiscard]] static bool makeCanonical( string_view path, string& outResult );
        /** @brief 작업 폴더입니다(구분자 `/`). */
        [[nodiscard]] static bool getCurrentFolder( string& outResult );
        /** @brief 작업 폴더를 바꿉니다. */
        [[nodiscard]] static bool setCurrentFolder( string_view path );
        /** @brief 이 프로세스의 실행 파일 경로입니다(구분자 `/`, 링크는 푼다). 경로가 길어도 자르지 않는다 - 다 담지 못하면 false 입니다. */
        [[nodiscard]] static bool getExecutablePath( string& outResult );
        /** @brief 임시 폴더입니다(구분자 `/`). 끝 구분자는 OS 가 준 그대로다 — 떼는 규칙은 `FileUtil::getTempFolder` 가 `trimTrailingSlashes` 하나로 맡는다. */
        [[nodiscard]] static bool getTempFolder( string& outResult );
        /**
         * @brief 폴더의 바로 아래 항목(한 단계)마다 @p visit 를 부릅니다. `.` · `..` 는 건너뜁니다. 순서는 정해져 있지 않습니다.
         * @return 폴더를 열 수 있었으면 true(콜백이 멈춘 것도 포함)입니다. 열지 못하면 false 입니다.
         */
        [[nodiscard]] static bool forEachChild( string_view folder, ChildVisitFn visit, void* pContext );
        /** @brief 직전에 실패한 OS 호출의 이유입니다(`GetLastError` · `errno` 를 문장으로). 실패 경로에서만 부른다 - 문자열을 만든다. */
        [[nodiscard]] static string describeLastError();
        /**
         * @brief 직전 실패가 다른 프로세스가 대상을 잠깐 쥔 탓(다시 하면 될 수 있는 실패)인지입니다. 기다렸다 다시 할지를 이것으로 가른다.
         * @details Windows 는 공유 위반 · 접근 거부 · 잠금 위반(파일 감시 · 백신 · 에디터가 연 파일)이다. POSIX 는 이름 바꾸기가 연 파일 때문에 지지 않아 늘 false 다 —
         *          폴더 대상 · 권한 · 다른 파일 시스템(EISDIR · EACCES · EXDEV)은 다시 해도 같다.
         */
        [[nodiscard]] static bool isLastErrorTransientLock();
    };
} // namespace sw
