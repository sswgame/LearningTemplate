/**
 * @file ParallelForSiteTable.h
 * @brief `TaskSubsystem::parallelFor` 를 부른 자리(파일 · 줄)마다 부른 스레드와 워커가 돈 청크 수를 셉니다. 개발 구성에만 있습니다.
 * @details 병렬로 낸 일이 실제로 나뉘었는지는 구간 시간만으로 알 수 없다. 워커가 늦게 깨면 부른 스레드가 혼자 다 돌고도 시간은 비슷하게 나온다.
 *          자리는 `ParallelSchedule` 의 팩토리가 기본 인자로 받으므로 부르는 곳은 고치지 않는다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/source_location.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @struct ParallelForSite
     * @brief `parallelFor` 를 부른 자리 하나의 청크 수입니다. 직렬로 돈 구간은 부른 스레드의 청크 하나로 셉니다.
     */
    struct ParallelForSite
    {
        string _file;      ///< 소스 경로의 사본. 부른 모듈이 핫 리로드로 내려가면 원본 글이 사라진다
        string _name;      ///< 보고에 적는 이름 — `파일 이름:줄`
        uint32 _line{ 0 }; ///< 줄 번호
        SW_DEV_MEMBER( DevCounter )
        _callerChunkCount; ///< 부른 스레드가 돈 청크 수
        SW_DEV_MEMBER( DevCounter )
        _workerChunkCount; ///< 티켓을 집은 스레드(대개 워커)가 돈 청크 수

        /** @brief 청크 @p chunkCount 개를 더합니다. @p pSite 가 nullptr(배포 · 세지 않는 그룹)이면 아무 일도 없습니다. */
        SW_INLINE static void addChunks( const ParallelForSite* pSite, bool bCaller, uint32 chunkCount )
        {
            if ( pSite == nullptr )
                return;
            if ( bCaller )
                pSite->_callerChunkCount.add( chunkCount );
            else
                pSite->_workerChunkCount.add( chunkCount );
        }
    };

    /** @brief 자리 하나의 지난번 이후 청크 수입니다(`TaskSubsystem::WaitStats`). */
    struct ParallelForSiteStats
    {
        const utf8* _pName{ nullptr };      ///< `파일 이름:줄`. 태스크 매니저가 사는 동안 유효하다
        uint32      _siteIndex{ 0 };        ///< 그 매니저 안에서 바뀌지 않는 자리 번호(받는 쪽이 이름 대신 찾는 키)
        uint64      _callerChunkCount{ 0 }; ///< 부른 스레드가 돈 청크 수
        uint64      _workerChunkCount{ 0 }; ///< 티켓을 집은 스레드(대개 워커)가 돈 청크 수
    };

    /**
     * @class ParallelForSiteTable
     * @brief 부른 자리의 표입니다. 찾기는 잠금이 없고, 처음 부른 자리만 메모리를 잡습니다.
     * @details 열린 주소 해시다. 칸은 지우지 않으므로 여러 스레드가 같은 자리를 함께 처음 넣어도 같은 칸에 모인다.
     */
    class SW_API ParallelForSiteTable
    {
    public:
        /** @brief 셀 수 있는 자리 수입니다. 저장소의 호출 자리는 백 곳 남짓이라 표가 성기게 남는다. */
        static constexpr uint32 kCapacity = 512;

        /** @brief @p location 의 자리입니다. 처음이면 만들고, 표가 차면 한 번 알리고 nullptr 입니다. 어느 스레드에서나 부릅니다. */
        [[nodiscard]] ParallelForSite* getOrCreate( const source_location& location );
        /** @brief 지난번 이후 돈 자리마다 청크 수를 꺼내고 0 으로 되돌립니다. 한 스레드만 부르고, 돌려준 목록은 다음에 부를 때까지 유효합니다. */
        [[nodiscard]] span<const ParallelForSiteStats> take();

    private:
        /** @brief 겹친 해시에서 다음 칸을 보는 횟수의 상한입니다. */
        static constexpr uint32 kMaxProbe = 32;

        PagedArray<ParallelForSite, PagedArrayIndexed<1, kCapacity>> _siteTable;
        vector<ParallelForSiteStats>                                 _listTaken; ///< `take` 가 돌려주는 목록(프레임마다 다시 쓴다)
    };

    namespace build
    {
        /** @brief 배포의 자리 표입니다. 찾기가 컴파일 때 nullptr 이라 세는 갈래가 사라집니다. */
        template <>
        struct AbsentInShipping<ParallelForSiteTable>
        {
            SW_DEV_MEMBER_GUARD( AbsentInShipping )

            template <typename TLocation>
            [[nodiscard]] constexpr ParallelForSite* getOrCreate( const TLocation& /*location*/ ) const noexcept
            {
                return nullptr;
            }
            [[nodiscard]] constexpr span<const ParallelForSiteStats> take() const noexcept { return {}; }
        };
    } // namespace build
} // namespace sw
