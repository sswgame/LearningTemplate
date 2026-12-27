/**
 * @file FakeFileWatcher.h
 * @brief OS 를 쓰지 않는 파일 감시자입니다. 파일 감시 창구(`FileChangeWatcher`)를 쓰는 테스트가 변경을 직접 넣는다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Dev/Tools/FileWatch/FileWatcher.h"

namespace sw
{
    /** @class FakeFileWatcher @brief 파일 머리말 참고. 열린 감시자는 테스트가 든 목록에 오르고, 닫히면 그 자리가 nullptr 이 된다. */
    class FakeFileWatcher final : public FileWatcher
    {
    public:
        static constexpr size_t kQueueCapacity = _s_kMaxQueuedEvent; ///< 이보다 많이 쌓이면 뒤의 사건을 버리고 리스캔 하나로 바꾼다

        explicit FakeFileWatcher( vector<FakeFileWatcher*>& listOpen )
            : _listOpen{ listOpen }
        {
        }
        ~FakeFileWatcher() override
        {
            for ( size_t index = 0; index < _listOpen.size(); ++index )
            {
                if ( _listOpen[index] == this )
                    _listOpen[index] = nullptr;
            }
        }

        [[nodiscard]] bool startWatching( const DiskPath& folderPath, ScanDepth /*depth*/ ) override
        {
            _folderPath = folderPath;
            _listOpen.push_back( this );
            return true;
        }
        void stopWatching() override {}
        void push( FileWatcherAction action, string_view filename ) { pushChange( action, _folderPath.str(), filename ); }
        /** @brief OS 버퍼가 넘친 모양입니다(Windows 워커가 받은 바이트가 0 일 때 내는 것과 같다). */
        void pushOverflow() { pushRescan(); }
        /** @brief 워커가 OS 오류로 감시를 잃은 모양입니다(지워진 루트 · 읽기 실패). */
        void loseWatch() { reportWatchLost( "test lost the watch" ); }

    private:
        vector<FakeFileWatcher*>& _listOpen; ///< 테스트가 든 열린 감시자 목록(닫히면 nullptr)
    };
} // namespace sw
