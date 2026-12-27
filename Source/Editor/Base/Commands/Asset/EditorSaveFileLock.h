/**
 * @file EditorSaveFileLock.h
 * @brief 거절 시나리오(`panel.lockSaveFiles` · `panel.unlockSaveFiles`)가 읽기 전용으로 잠근 파일을 기억하고 반드시 되돌리는 자리입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

namespace sw::editor
{
    /**
     * @class EditorSaveFileLock
     * @brief 잠금은 `EditorAssetSubsystem` 이 값으로 쥐고, 그 값이 사라지거나 되돌아갈 때(시나리오 통과 · 실패 · 시간 초과 · 창 닫힘의 종료, 체인 단계 초기화의 `resetToFreshEditor`) 쓰기를 되돌린다.
     * @details 잠그기 전에 목록을 이 프로세스의 파일 세션 폴더(`FileSession`) 안 장부에 먼저 적는다. 프로세스가 죽어 소멸자가 돌지 못해도 그 세션의 OS 잠금이 풀리므로
     *          다음 잠금 · 체인 단계 초기화(`releaseStaleLocks`)가 주인이 끝난 장부만 골라 푼다. 메모리에만 두면 시나리오가 `panel.unlockSaveFiles` 전에 끊길 때 저장소의 설정 파일이
     *          읽기 전용으로 남는다. 유니티 테스트의 `TearDown` · 언리얼 Automation 의 정리 단계처럼 단계가 어떻게 끝나든 부작용을 되돌리는 자리다.
     */
    class EditorSaveFileLock
    {
    public:
        /** @brief 파일 세션 폴더 안의 장부 파일 이름입니다. */
        static constexpr const utf8* kLockRecordFileName = "LockedSaveFiles";

        EditorSaveFileLock() = default;
        ~EditorSaveFileLock();
        EditorSaveFileLock( const EditorSaveFileLock& )            = delete;
        EditorSaveFileLock& operator=( const EditorSaveFileLock& ) = delete;

        /** @brief @p listPath 의 지금 글을 붙잡고 있는 파일을 모두 읽기 전용으로 둡니다. 앞 잠금이 남아 있으면 먼저 풉니다. 하나라도 못 읽거나 못 잠그면 이유이고 잠근 것은 되돌립니다. */
        [[nodiscard]] expected<void> lock( const vector<DiskPath>& listPath );
        /** @brief 잠근 파일의 쓰기를 모두 되돌리고 장부를 지웁니다. 잠긴 동안 글이 바뀐(없던 파일이 생긴) 첫 경로를 돌려주고, 모두 그대로면 빈 값입니다. */
        [[nodiscard]] optional<AbsolutePath> unlock();
        /** @brief 잠근 파일의 쓰기를 모두 되돌리고 장부를 지웁니다. 글을 견주지 않는다(`unlock` 이 견준다). */
        void release();
        /**
         * @brief 이 프로세스와 주인이 끝난 파일 세션이 장부에 남긴 잠금을 풉니다(장부가 없으면 할 일이 없다). 살아 있는 다른 프로세스의 것은 둡니다. 체인 단계 초기화와 `lock` 이 부른다.
         * @details 주인이 끝났는지는 그 세션의 OS 잠금을 잡을 수 있는지로 정한다(`FileSession::recoverAbandoned`) — pid 는 다시 쓰여 살아 있는 남과 죽은 주인을 가르지 못한다.
         */
        static void releaseStaleLocks();

    private:
        vector<pair<AbsolutePath, optional<string>>> _listLockedText{}; ///< 잠근 파일과 그때 글(없던 파일은 빈 값)
    };
} // namespace sw::editor
