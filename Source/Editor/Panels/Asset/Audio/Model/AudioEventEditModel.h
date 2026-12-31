/**
 * @file AudioEventEditModel.h
 * @brief 오디오 이벤트 창의 "고치기" 상태입니다 — 파일에서 읽은 라이브러리 사본, 고치는 이벤트, 저장하지 않은 표시.
 * @details 엔진 설명자는 오디오 스레드가 참조하므로 사본을 고치고 저장할 때 파일로 쓴다. ImGui 없이 값만 다룬다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"

#include "Engine/Audio/Asset/AudioEventLibrary.h"
#include "Engine/Audio/AudioPublishedState.h"

namespace sw
{
    struct AudioAttenuationDef;

    class AudioSubsystem;
} // namespace sw

namespace sw::editor
{
    /**
     * @class AudioEventEditModel
     * @brief 라이브러리 사본 하나를 고치는 세션입니다. 라이브러리 이름이 비어 있으면 고치는 중이 아닙니다.
     * @details 문서를 읽으면(기반의 `loadDocument`) 고치기가 시작된다. 같은 라이브러리를 다시 읽으면 고치던 이벤트가 그대로다.
     *          정적 함수는 오디오 이벤트 창이 그리는 테이블 행(이벤트 목록 거르기 · 이벤트 속성 행 · 재생 중 인스턴스 행 · 보이스 프로파일)을 엔진 상태에서 만든다.
     *          ImGui 를 쓰지 않아 단위 테스트가 바로 부른다.
     */
    class AudioEventEditModel final : public EditorDocumentModel<AudioEventLibrary>
    {
    public:
        /** @brief 이벤트 속성 테이블의 한 줄입니다(이름 · 값). */
        struct FieldRow
        {
            const utf8* _pLabel{ "" }; ///< 현지화한 필드 이름이다(정적 수명).
            string      _value{};      ///< 단위까지 붙인 값이다.
        };

        /** @brief 보이스 가상화 프로파일러 한 장입니다(실제 · 가상 보이스 수와 상한). */
        struct VoiceProfile
        {
            uint32  _realVoiceCount{ 0 };
            uint32  _virtualVoiceCount{ 0 };
            uint32  _voiceCount{ 0 }; ///< 실제 + 가상 + 클립 대기 보이스다.
            uint32  _peakRealVoiceCount{ 0 };
            uint32  _maxRealVoiceCount{ 0 }; ///< 0 이면 믹서 그래프가 아직 없다.
            uint32  _maxVoiceCount{ 0 };
            uint64  _playedEventCount{ 0 };
            uint64  _droppedEventCount{ 0 };
            uint32  _instanceCount{ 0 };
            float32 _realUsage{ 0.0f };  ///< 실제 보이스 수 / 실제 상한([0, 1]로 자른다).
            float32 _voiceUsage{ 0.0f }; ///< 보이스 수 / 보이스 상한([0, 1]로 자른다).
            bool    _bRealLimitReached{ false };
            bool    _bVoiceLimitReached{ false };
        };

        AudioEventEditModel();

        /**
         * @brief 문서 @p path 를 워커에서 읽어 두고, 다 읽었으면 true 입니다. 그리기마다 부른다. 이어지는 `loadDocument( path )` 는 파일을 다시 읽지 않고 읽어 둔 것을 넘겨받는다.
         * @details 라이브러리 XML 은 수천 줄이라 창이 처음 여는 프레임에 게임 스레드가 읽으면 그 프레임이 멈췄다. 빈 경로는 읽을 것이 없어 바로 true 다.
         * @param outBaseline 워커가 읽기 앞에 잰 디스크 기준(`AssetReadBaseline`)
         */
        [[nodiscard]] bool prepareRead( string_view path, optional<AssetReadBaseline>& outBaseline );
        /** @brief 읽어 둔 것을 버립니다. 넘겨받은 뒤에 불러, 다음 `loadDocument` 가 파일을 새로 읽게 한다. */
        void discardPreparedRead() { _preparedRead.reset(); }

        /** @brief 사본을 버리고 고치기를 끝냅니다. */
        void end();
        /** @brief 사본을 파일에 씁니다. 검사를 통과하지 못하면 쓰지 않고 false 입니다(미저장 표시는 문서 패널이 든다). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer );

        /** @brief 속성 그리드가 사본을 고쳤습니다. "Edit Audio Event" 로 알립니다(끄는 동안은 상호작용 구간 하나, 이름은 모델이 정한다, 감사 E-16). */
        void markPropertyEdited() const;
        /** @brief @p libraryName 을 고치는 중이면 true 입니다. */
        bool isEditing( const hashed_string& libraryName ) const { return _libraryName.empty() == false && _libraryName == libraryName; }
        bool isEditingAny() const { return _libraryName.empty() == false; }

        AudioEventLibrary&       editLibrary() { return _library; }
        const AudioEventLibrary& getLibrary() const { return _library; }
        const hashed_string&     getEventName() const { return _eventName; }
        void                     selectEvent( const hashed_string& eventName ) { _eventName = eventName; }
        /** @brief 고치는 이벤트입니다. 지웠거나 없으면 nullptr 입니다. */
        AudioEventDef* findEvent() { return _library.findEvent( _eventName ); }

        /** @brief 고치는 이벤트를 복제하고 사본을 고릅니다. */
        void duplicateEvent();
        /** @brief 고치는 이벤트를 지우고 첫 이벤트를 고릅니다. 없는 이벤트면 false 입니다. */
        bool removeEvent();

        /** @brief 사본 라이브러리를 저장과 같은 XML 글로 씁니다(문서 되돌리기의 글). 고치는 중이 아니면 빈 글입니다. */
        string captureText() const;
        /** @brief 되돌리기가 준 글로 사본을 다시 읽습니다. 고치던 이벤트가 사라졌으면 첫 이벤트를 고릅니다. 고치는 중이 아니거나 읽지 못하면 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );

        // ------------------------------------------------------------------------------
        // 창이 그리는 행 만들기(엔진 상태 → 값)
        // ------------------------------------------------------------------------------
        /** @brief @p listName 에서 @p filter 를 (대소문자 무시) 품은 이름만 사전순으로 @p outListName 에 담습니다. 필터가 비면 전부입니다. */
        static void filterEventNames( const vector<hashed_string>& listName, string_view filter, vector<hashed_string>& outListName );
        /**
         * @brief 오디오 서비스가 돌면 그 엔진이 게시한 통계를 @p outStats 에 담고 true 입니다. 서비스가 없거나 서지 않았으면 false 입니다.
         * @details 서비스 · 엔진은 여기(Model)서만 찾는다 — 창과 감시 값은 값만 받는다(MVVM 계약).
         */
        [[nodiscard]] static bool tryGetStats( AudioEngineStats& outStats );
        /**
         * @brief 이벤트 라이브러리가 바뀌었으면(엔진이 새로 떴거나 세대가 바뀜) 이벤트 이름을 @p outListName 에 다시 모으고 true 입니다.
         * @param inoutEngineKey 지난번에 모은 엔진의 표지(비교에만 쓴다 — 창이 값으로 든다)
         * @param inoutGeneration 지난번에 모은 때의 라이브러리 세대
         */
        [[nodiscard]] static bool collectEventNamesIfChanged( const void*& inoutEngineKey, uint32& inoutGeneration, vector<hashed_string>& outListName );
        /** @brief 재생 중인 인스턴스 상태를 @p outListStatus 에 담습니다(비우고 채운다). */
        static void collectInstanceStatuses( vector<AudioInstanceStatus>& outListStatus );
        /** @brief 이벤트 @p eventName 의 설명자 · 감쇠 · 그것을 가진 라이브러리 경로를 찾습니다. 없으면(라이브러리가 언로드됨) false 입니다. */
        [[nodiscard]] static bool tryGetEventDesc( const hashed_string& eventName, AudioEventDef& outEventDesc, hashed_string& outLibrary, AudioAttenuationDef& outAttenuation );
        /** @brief 이벤트 @p eventName 을 한 번 보냅니다(Post Event — 재생 id 는 쓰지 않는다, 끝나면 저절로 멈춘다). */
        static void postEvent( const hashed_string& eventName );

        /** @brief 데이터 파일 @p path 를 연결된 도구로 엽니다(`EditorAssetCommands::openPath`). 여는 도구가 없으면 false 입니다. */
        [[nodiscard]] static bool openDataFile( string_view path );
        /** @brief 이벤트 설명자와 감쇠 프리셋에서 속성 테이블 행을 만듭니다(비우고 채웁니다). 감쇠 이름이 비면 반경 줄은 "2D" 입니다. */
        static void makeEventFieldRows( const AudioEventDef& eventDesc, const AudioAttenuationDef& attenuation, vector<FieldRow>& outListRow );
        /**
         * @brief 재생 중 인스턴스 테이블 행을 만듭니다(비우고 채웁니다). @p eventFilter 가 비지 않으면 그 이벤트만 담습니다.
         * @details 남은 시간이 짧은 것이 위에 오고, 끝을 모르는 것(반복 · 클립 대기)은 맨 아래에 재생 id 순으로 둡니다.
         */
        static void makeInstanceRows( const vector<AudioInstanceStatus>& listStatus, const hashed_string& eventFilter, vector<AudioInstanceStatus>& outListRow );
        /** @brief 엔진 통계에서 보이스 프로파일을 만듭니다. */
        static VoiceProfile makeVoiceProfile( const AudioEngineStats& stats );
        /** @brief 남은 시간 칸의 글입니다. 음수면 "loop" 계열 표시(현지화)이고, 아니면 "1.25 s" 입니다. */
        static string formatRemainingSeconds( float32 seconds );

    private:
        /** @brief 워커에 넘기는 읽을 문서입니다. 디스크 자리는 게임 스레드가 푼다. */
        struct ReadRequest
        {
            string             _path{};
            optional<DiskPath> _diskPath{};
        };
        /** @brief 워커가 읽어 둔 문서입니다. */
        struct PreparedRead
        {
            string                      _path{};
            optional<AssetReadBaseline> _baseline{};
            AudioEventLibrary           _library{};
            bool                        _bRead{ false };
        };

        /** @brief 워커 본문(`EditorBackgroundJob::start`)입니다. 디스크 기준을 잰 뒤 라이브러리를 읽는다. */
        static optional<PreparedRead> readInBackground( const ReadRequest& request, const StopToken& stopToken );

        expected<ReadResult, string> readDocument( string_view path, AudioEventLibrary& outStaged, string& outStatus ) const override;
        void                         applyDocument( string_view path, AudioEventLibrary&& staged, ReadResult result ) noexcept override;

        /** @brief 에디터의 오디오 서비스입니다. 없으면(에디터 밖) nullptr 입니다. Model 안에서만 찾는다. */
        static AudioSubsystem* findAudioSubsystem();
        /** @brief 에디터의 오디오 서비스입니다(에디터는 오디오를 짓는 구성이라 늘 있다 — 전용 서버 구성만 오디오를 짓지 않는다). 없으면 멈춘다. */
        static AudioSubsystem& getAudioSubsystem();

    private:
        AudioEventLibrary _library;
        hashed_string     _libraryName; ///< `_library` 를 읽은 에셋
        hashed_string     _eventName;   ///< 사본에서 고치는 이벤트

        EditorBackgroundJob<ReadRequest, PreparedRead> _readJob;
        optional<PreparedRead>                         _preparedRead; ///< 워커가 읽어 온, 아직 넘겨받지 않은 문서
        string                                         _readingPath;  ///< `_readJob` 에 마지막으로 낸 경로
    };
} // namespace sw::editor
