/**
 * @file EditorFileCollectJob.h
 * @brief 폴더의 파일 목록을 워커에서 모으는 잡입니다(코어 파일 함수만 쓴다).
 * @details 공통 규약(락 · 세대 · 완료 플래그)은 `EditorBackgroundJob` 에 있고 이 잡은 입력 형식과 본문(`EditorFileCollectInput::collect`)만 가진다.
 *          드는 쪽은 `start<&EditorFileCollectInput::collect>( "EditorFileCollect", 입력 )` 으로 낸다.
 *          헤더는 잡 뼈대만 include 한다 — 패널 Model 이 잡을 값으로 들어도 커맨드 동작이 View 로 새지 않는다
 *          (`Config/Build/Layers/EditorLayers.toml` 의 `[panelViewAllowed]`). 본문이 부르는 파일 함수는 .cpp 가 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Job/EditorBackgroundJob.h"

namespace sw
{
    enum class ScanDepth : uint8; // Core/File/FileUtil.h — 값으로만 넘겨 헤더를 끌어오지 않는다
} // namespace sw

namespace sw::editor
{
    /** @brief 폴더들, 확장자, 훑는 깊이로 파일을 모으는 잡의 입력이고, 그 본문의 주인입니다. */
    struct EditorFileCollectInput
    {
        vector<DiskPath> _listFolder; ///< 차례로 훑는다(게임이 싣는 팩마다의 폴더 — `EditorPaths::collectGamePackFolders`)
        string           _extension;
        ScanDepth        _depth{}; ///< 처음 값은 `ScanDepth::TopOnly`

        /** @brief 워커 본문(`EditorBackgroundJob::start`): 폴더를 차례로 훑어 파일을 모읍니다. 종료 신호로 훑기가 멈췄으면 짧은 목록을 싣지 않는다. */
        static optional<vector<DiskPath>> collect( const EditorFileCollectInput& input, const StopToken& stopToken );
    };

    /** @brief 폴더의 파일 목록을 워커에서 모으고 게임 스레드에서 꺼내는 잡입니다. */
    using EditorFileCollectJob = EditorBackgroundJob<EditorFileCollectInput, vector<DiskPath>>;

    /**
     * @class EditorFileCollectList
     * @brief 배경에서 훑어 채우는 파일 목록입니다(프리셋 메뉴). 저장 뒤 `markStale` 하면 다음 `poll` 이 다시 훑는다.
     */
    class EditorFileCollectList
    {
    public:
        EditorFileCollectList()
            : _job{}
            , _listFile{}
            , _bStale{ SW_TRUE }
            , _reserved{ 0 }
        {
        }

        /** @brief 다음 `poll` 이 다시 훑게 합니다. 지금 훑는 중이면 그 결과를 받은 뒤 한 번 더 훑는다. */
        void                    markStale() { _bStale = SW_TRUE; }
        const vector<DiskPath>& getFiles() const { return _listFile; }

        /**
         * @brief 끝난 훑기 결과를 받고, 낡았으면 @p makeInput() 이 준 입력으로 다시 훑기를 겁니다. 메뉴가 열린 동안 그리기마다 부른다.
         * @return 훑는 중이면 true 입니다.
         */
        template <typename TMakeInput>
        bool poll( TMakeInput&& makeInput )
        {
            vector<DiskPath>     listNewFile;
            const AsyncLoadState state = _job.take( listNewFile );
            if ( state == AsyncLoadState::Ready )
                _listFile = std::move( listNewFile );
            if ( state == AsyncLoadState::Pending )
                return true;
            if ( _bStale == SW_FALSE )
                return false;
            // 깃발은 훑기를 거는 때 내린다. 결과를 받을 때 내리면 훑는 사이에 저장한 파일이 목록에서 빠진 채 남는다.
            _bStale = SW_FALSE;
            _job.start<&EditorFileCollectInput::collect>( "EditorFileCollect", makeInput() );
            return true;
        }

    private:
        EditorFileCollectJob   _job;
        vector<DiskPath>       _listFile;
        uint8                  _bStale   : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw::editor
