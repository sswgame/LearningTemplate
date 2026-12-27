/**
 * @file FileWriteTarget.h
 * @brief 바꿀 디스크 자리 하나의 가두기 증명(`FileWriteTarget`)입니다. 쓰기 · 지우기 · 옮기기는 판정 때 연 부모 폴더 핸들을 기준으로 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/PathUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    /**
     * @brief 판정과 쓰기가 함께 쓰는 연 폴더(핸들 + 그 핸들에서 읽은 실제 자리)입니다. 여닫기는 `PlatformFileSystem::openHeldFolder` · `closeHeldFolder` 가 하고
     *        `PlatformFileSystem` 의 `*Child*` 연산이 받는다(복사해도 핸들은 하나라 주인은 `FileWriteTarget` 하나다).
     * @details 폴더를 연 뒤 경로의 링크를 바꿔도 이 핸들 기준 연산은 연 폴더에서 일어난다. 언리얼 `IFileHandle` · Godot `FileAccess` 처럼 연 핸들이 기준이다.
     */
    struct HeldFolder
    {
        NativeFileHandle _handle{ kInvalidNativeFileHandle }; ///< Windows `HANDLE` · POSIX 서술자
        string           _realPath{};                         ///< 연 핸들에서 읽은 실제 자리(`/` 구분, 링크 없음)
    };

    /**
     * @brief 판정에 쓰는 폴더 하나의 글과, 한 번 푼 실제 자리입니다. 쓰기마다 같은 폴더를 견주는 쪽(지킬 뿌리를 든 쓰기 게이트)이 세울 때 한 번 만든다.
     * @details `FileWriteTarget::isUnder` · `canReach` 의 경로 판은 부를 때마다 폴더를 푼다(폴더 열기 + 실제 자리 읽기) — 쓰기마다 같은 폴더 여럿을 견주면 쓰기 하나에 그 수만큼 더 든다.
     *          푼 자리는 만든 때의 것이라 그 뒤 폴더의 링크를 바꾸면 다시 만든다. 대상 쪽 실제 자리는 늘 쓰기 때 연 핸들에서 읽으므로 판정과 쓰기가 갈라지지 않는 것은 그대로다.
     */
    struct SW_API ResolvedFolder
    {
        AbsolutePath _path{};     ///< 폴더 글
        AbsolutePath _realPath{}; ///< 링크를 푼 자리(`FileUtil::resolveRealPath`). 풀 수 없으면 비었다

        /** @brief @p folder 를 지금 한 번 풉니다. */
        [[nodiscard]] static ResolvedFolder resolve( const AbsolutePath& folder );
    };

    /**
     * @class FileWriteTarget
     * @brief 바꿀 자리 하나입니다. 부모 폴더(없으면 가장 깊이 있는 조상)를 열어 쥐고, 그 핸들에서 읽은 실제 자리로 쓰기 정책을 지난 값만 만들어진다(`open`).
     * @details 판정과 쓰기 사이에 경로의 링크를 바꾸는 경합(TOCTOU)을 막는다. `FileUtil` 의 바꾸는 입구는 판정한 경로 글을 다시 열지 않고 이 값이 쥔 폴더 핸들 기준으로
     *          쓴다(`PlatformFileSystem::*Child*`). 언리얼 `IFileHandle` · Godot `FileAccess` 처럼 연 핸들이 기준이고, Win32 에 `openat` 이 없어 Windows 는 `NtCreateFile` 의 `RootDirectory` 를
     *          그 자리에 쓴다. 쓰기 게이트(`FileWritePolicy::registerWriteFilter`)는 이 값만 받으므로 경로 글로 판정하고 따로 쓰는 꼴을 만들 수 없다.
     *          부르는 쪽의 가두기(이 폴더 안에서만 지운다)는 `isUnder` · `canReach` 로 판정하고, 같은 값을 `FileUtil::removeFile( const FileWriteTarget& )` 같은 입구에 넘긴다.
     *          핸들을 쥐므로 옮길 수만 있다.
     */
    class SW_API FileWriteTarget
    {
    public:
        /**
         * @brief @p path 의 부모 폴더를 열고 실제 자리를 읽은 뒤 쓰기 정책(쓰기 게이트 · 체크아웃 규칙 · 새 이름 규칙)을 지납니다. 폴더는 만들지 않는다(`createMissingParents`).
         * @return 경로가 비었거나, 부모로 가는 길에 열 수 없는 항목(끊어진 링크 · 파일 · 권한)이 있거나, 정책이 거절하면 오류입니다. 정책 거절은 `AccessDenied` 다.
         */
        [[nodiscard]] static expected<FileWriteTarget> open( const AbsolutePath& path );

        FileWriteTarget( FileWriteTarget&& other ) noexcept;
        FileWriteTarget& operator=( FileWriteTarget&& other ) noexcept;
        FileWriteTarget( const FileWriteTarget& )            = delete;
        FileWriteTarget& operator=( const FileWriteTarget& ) = delete;
        /** @brief 쥔 폴더를 닫습니다. */
        ~FileWriteTarget();

        /** @brief 부른 쪽이 준 경로(글)입니다. 체크아웃 · 새 이름 규칙과 로그 · 쓰기 관찰자가 이 글을 쓴다. */
        [[nodiscard]] const AbsolutePath& getPath() const { return _path; }
        /** @brief 연 폴더의 실제 자리에 아직 없는 마디와 이름을 이은 경로입니다. 쓰기는 이 자리에 일어난다. */
        [[nodiscard]] const AbsolutePath& getRealPath() const { return _realPath; }
        /** @brief 허용 판정입니다. 글과 실제 자리가 모두 @p folder(글, 또는 링크를 푼 자리) 아래면 true 입니다. 폴더 쪽을 풀 수 없으면 false 다. */
        [[nodiscard]] bool isUnder( const AbsolutePath& folder, RootInclusion inclusion ) const;
        /** @brief 막는 판정입니다. 글이나 실제 자리가 @p folder 의 글이나 링크를 푼 자리 아래면 true 입니다(지킬 폴더 자체가 정션인 개발 기계의 `Content/` 도 잡는다). */
        [[nodiscard]] bool canReach( const AbsolutePath& folder, RootInclusion inclusion ) const;
        /** @brief `isUnder` 의 미리 푼 폴더 판입니다. 폴더를 다시 풀지 않아 디스크를 읽지 않는다. */
        [[nodiscard]] bool isUnder( const ResolvedFolder& folder, RootInclusion inclusion ) const;
        /** @brief `canReach` 의 미리 푼 폴더 판입니다. 폴더를 다시 풀지 않아 디스크를 읽지 않는다. */
        [[nodiscard]] bool canReach( const ResolvedFolder& folder, RootInclusion inclusion ) const;

        /** @brief 부모 폴더가 있어 연 폴더가 곧 부모면 true 입니다. 거짓이면 `createMissingParents` 전에는 그 안에 쓸 수 없다. */
        [[nodiscard]] bool hasParent() const { return _missingList.empty(); }
        /**
         * @brief 없는 부모 마디를 연 폴더 기준으로 하나씩 만들고 엽니다(`mkdirat` 뒤 링크를 따라가지 않고 연다). 판정 뒤에 부르므로 거절된 쓰기는 빈 폴더를 남기지 않는다.
         * @return 하나라도 만들었으면 true 입니다. 그새 그 이름에 링크 · 파일이 생겨 열 수 없으면 오류다.
         */
        [[nodiscard]] expected<bool> createMissingParents();
        /** @brief 쥔 폴더입니다(`PlatformFileSystem::*Child*` 가 받는다). `hasParent` 가 참일 때 부모다. */
        [[nodiscard]] const HeldFolder& getFolder() const { return _folder; }
        /** @brief 바꿀 이름(경로의 마지막 마디)입니다. */
        [[nodiscard]] const string& getName() const { return _name; }

    private:
        FileWriteTarget() = default;
        void close();

    private:
        AbsolutePath   _path{};
        AbsolutePath   _realPath{};
        HeldFolder     _folder{};
        vector<string> _missingList{}; ///< 연 폴더 아래 아직 없는 마디(부모까지), 위에서부터
        string         _name{};
    };
} // namespace sw
