/**
 * @file LocalizationSubsystem.h
 * @brief 다국어(로컬라이제이션) 관리자를 정의합니다. 싱글톤이 아니라 엔진 서비스 `engine::EngineScopeUtil::getSubsystem<LocalizationSubsystem>()` 로 얻습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Content/ContentSource.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Text/Localization/CultureInfo.h"
#include "Engine/Text/Localization/LocalizationLookup.h"
#include "Engine/Text/Localization/LocalizationProjectSet.h"
#include "Engine/Text/Localization/TimeZoneInfo.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Subscription;
    class TextArgumentList;

    /**
     * @struct LocalizationModuleProject
     * @brief 키트 모듈 하나가 실행 중에 올리는 현지화 프로젝트입니다(`SW_LOCALIZATION_PROJECT`). 그 모듈이 올라온 동안만 글이 조회 사슬에 든다.
     * @details 언리얼 플러그인의 현지화 타깃(`.uplugin` 의 LocalizationTargets — 플러그인이 켜지면 그 표를 붙인다)과 같은 자리다. 배포본은 매니페스트 없이 켜진 키트만
     *          링크하므로 등록 줄이 곧 "그 키트가 있다" 이다. 등록자는 정적 초기화에서 목록에 올리기만 하고, 관리자가 단계 경계(`ModuleLoadStage` · 엔진 기본 에셋)에서 올린다.
     */
    struct SW_API LocalizationModuleProject
    {
        static constexpr const utf8* kEntryType = "Localization module project";

        const utf8* _pProjectPath; ///< 프로젝트 에셋 id(`common/localization/kits/chat/chat.locproject.xml`)

        const utf8* getEntryName() const { return _pProjectPath; }
        /** @brief 등록 목록입니다. 함수 정적이라 다른 DLL 의 정적 등록자가 먼저 와도 비어 있는 채로 선다. 모듈 로더 스레드가 올려 잠금을 든다. */
        static LockedRegistrationList<const LocalizationModuleProject>& getEntries();
    };

    /** @brief 키트 모듈이 두는 현지화 프로젝트 정적 등록자입니다(모듈이 내려가면 뺀다). */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( LocalizationModuleProjectAutoRegister, LocalizationModuleProject );

    /**
     * @class LocalizationSubsystem
     * @brief 문화권 테이블과 로컬라이제이션 프로젝트(원문 테이블 + 문화권 번역 테이블)를 로드해 키를 지금 문화권의 텍스트로 바꾸고, 문화권에 맞춰 메시지를 포맷합니다.
     * @details 조회 순서는 지금 문화권, 그 부모(`ko_kr` → `ko`), 폴백 문화권, 그 부모, 로드한 프로젝트들의 원문 문화권입니다(언리얼 culture fallback,
     *          유니티 Locale fallback). 낡은(stale) 번역과 검토(review) 번역은 화면에 내지 않고 순서의 다음으로 넘어갑니다.
     *          의사 문화권(`qps_ploc`, `qps_plocm`, 문화권 테이블의 `pseudo`)은 원문을 변환해 만든 테이블이고 Dev 빌드에서만 고를 수 있습니다.
     *          조회가 돌려주는 `const utf8*` 는 이 관리자가 든 추가 전용 저장소(`LocalizedTextArena`)에 있어 다시 읽기와 언어 변경 뒤에도 유효합니다.
     *          올린 글은 `LocalizationProjectSet`, 조회 표와 언어는 `LocalizationLookup` 이 가지며, 이 클래스는 둘을 잠금 하나로 묶고 바뀜을 알립니다. 글을 바꾸는 함수는
     *          잠금 한 번 안에서 바꾸고 다시 지은 뒤(`rebuildLocked`) 잠금 밖에서 알립니다(`publishTextChange`).
     */
    REFLECT( DevReflect )
    class SW_API LocalizationSubsystem : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 서브시스템 이름입니다. 종료할 것이 없고 수명(서비스 범위 — 엔진 범위보다 먼저 서고 나중에 사라진다)은 컬렉션이 정한다. */
        SW_SUBSYSTEM_NAME( "Localization", MemoryTag::EngineMisc );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 표시 글

        /** @brief 엔진의 언어 관리자로 섭니다 — 이 뒤로 언어를 바꾸면 엔진의 에셋 조건(`locale` 축)이 따라간다. */
        SubsystemInitResult initializeSubsystem() override;
        void                resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8*         findGameInstanceStateName() const override;

        using LanguageChangedCallback = sw::Delegate<void( string_view oldLanguage, string_view newLanguage )>;

        /** @brief 어느 언어에도 글이 없던 키의 기록입니다. 자기 잠금을 가져 어느 스레드에서나 부를 수 있습니다. */
        class SW_API MissingKeyTracker
        {
        public:
            MissingKeyTracker();

            /** @brief 키를 적습니다. 처음 적은 키면 true 입니다(한 번만 경고한다). */
            [[nodiscard]] bool add( string_view key );
            void               clear();
            bool               empty() const;
            /** @brief 적힌 키입니다(사전 순). */
            vector<string> collectKeys() const;

        private:
            mutable mutex          _mutex;
            set<string> _uniqueKey SW_GUARDED_BY( _mutex );
        };

        LocalizationSubsystem();
        ~LocalizationSubsystem() override;

        LocalizationSubsystem( const LocalizationSubsystem& )            = delete;
        LocalizationSubsystem& operator=( const LocalizationSubsystem& ) = delete;

        // ------------------------------------------------------------------------------
        // 2) 데이터: 문화권 테이블, 프로젝트, 낱개 테이블
        // ------------------------------------------------------------------------------
        /** @brief 문화권 테이블(`*.cultures.xml`)을 읽습니다. 의사 문화권의 테이블도 다시 만듭니다. */
        [[nodiscard]] bool loadCultureTable( const AssetID& assetID );
        /** @brief 시간대 표(`TimeZoneTable`)를 읽어 바꿉니다. 실패하면 오류를 남기고 false 이며 지금 표는 그대로입니다. */
        [[nodiscard]] bool loadTimeZoneTable( const AssetID& assetID );
        /** @brief 이름(IANA, 대소문자 구분)의 시간대를 @p outZone 에 복사합니다. 표에 없으면 false 이고 @p outZone 은 그대로입니다. */
        [[nodiscard]] bool tryGetTimeZone( string_view zoneName, TimeZoneInfo& outZone ) const;

        /**
         * @brief 로컬라이제이션 프로젝트(`*.locproject.xml`, 에셋 경로 또는 절대 경로)를 로드합니다. 원문 테이블들과 문화권 번역 테이블들을 읽습니다.
         * @details 이름이나 프로젝트 파일이 같은 프로젝트가 이미 있으면 바꾼다. 원문 테이블 두 개에 같은 키가 있으면 오류이고 앞의 것을 쓴다.
         *          적힌 파일(원문 · 번역) 하나라도 읽지 못하면 올리지 않고 false 다(앞에 올린 같은 이름의 프로젝트는 그대로).
         *          쿠킹본을 읽는 구성(`AssetIO::usesSource` 가 거짓)은 프로젝트 파일과, 조회 사슬에 든 문화권의 쿠킹된 이진 표(`LocalizationProject::makeCookedTablePath`)만
         *          읽는다(언리얼 `.locres` — 지금 문화권 + 폴백 사슬만). 언어가 바뀌면 사슬에 새로 든 표를 읽고 빠진 표는 내린다(감사 A-16).
         */
        [[nodiscard]] bool mountProject( const AssetID& assetID, LocalizationScope scope );
        /** @brief 그 범위의 프로젝트를 내립니다. */
        void unmountProjects( LocalizationScope scope );
        /**
         * @brief 키트 모듈이 등록한 프로젝트(`LocalizationModuleProject`)와 `Module` 범위의 탑재를 맞춥니다 — 새 등록은 올리고, 사라진 등록(내려간 모듈)은 뗀다.
         * @details 모듈 적재 단계(`ModuleLoadStage`)와 엔진 프로젝트 탑재(`EngineDefaultAssetsSubsystem`) 뒤에 부른다. 두 순서 어느 쪽이 먼저여도 같은 결과다.
         *          등록 목록이 앞에 맞춘 때와 같으면(`LocalizationModuleProject::getRegistrationGeneration`) 아무것도 하지 않고 그때의 결과를 돌려주므로 프레임마다 불러도 된다 —
         *          에디터 확장 모듈은 에디터가 선 뒤에도 올라오고 내려가서 에디터가 프레임 앞에서 부른다(`EditorModuleUnloadSubsystem::syncExtensionRegistrations`).
         * @return 올리지 못한 등록이 있으면 false 입니다(그 프로젝트의 읽기가 이유를 남겼다 — 키트 글이 빠진 채로 돌지 않게 기동을 멈춘다).
         */
        [[nodiscard]] bool syncModuleProjects();
        /** @brief 로드한 프로젝트 이름입니다(로드한 순서). */
        vector<string> getMountedProjectNames() const;
        /**
         * @brief @p source 의 문화권 테이블, 로드한 프로젝트, 낱개 테이블, 폴백 언어, 지금 언어를 이 관리자에 복사합니다(원래 것은 버립니다).
         * @details 관리자는 싱글톤이 아니므로 화면 하나만 다른 언어로 보이는 길이다 — 에디터 UI 미리보기가 사본을 만들어 자기 언어를 고른다
         *          파일은 다시 읽지 않고, 번역 상태 수와 의사 문화권 표도 사본에서 다시 만든다.
         *          콜백과 빠진 키 기록은 복사하지 않는다. 텍스트 버전은 오른다.
         */
        void copyStateFrom( const LocalizationSubsystem& source );
        /**
         * @brief 바뀐 파일이 로드한 프로젝트의 것이면 그 프로젝트를 다시 읽습니다(핫 리로드). 디스크 경로는 어느 프로젝트와도 맞지 않아 에셋 id 형식만 받는다.
         * @return 다시 읽었으면 `Reloaded`, 로드한 프로젝트의 파일이 아니면 `NotTracked`, 다시 읽지 못했으면(오류를 남기고 이전 글을 지켰다) `Failed`
         */
        [[nodiscard]] ReloadResult reloadChangedFile( const AssetID& changedID );
        /** @brief 그 경로가 로드한 프로젝트의 파일(프로젝트, 원문 테이블, 번역 테이블)인지 확인합니다. */
        bool isProjectFile( string_view path ) const;

        /** @brief 번역 테이블 XML(`TranslationTable` 형식)을 낱개 테이블로 로드합니다. 원문 확인 없이 프로젝트 위에 덮어씁니다(테스트와 도구). */
        [[nodiscard]] bool loadLanguageFromDetachedText( string_view languageCode, string_view xmlText );
        /** @brief 낱개 테이블에 문자열 하나를 넣고 텍스트 버전을 올립니다(콜백도 부른다). 키가 다른 키와 64 비트 해시가 같으면 오류를 남기고 넣지 않습니다. */
        void setString( string_view languageCode, const hashed_string& key, string_view value );
        /** @brief 그 언어의 낱개 테이블을 언로드합니다(프로젝트의 텍스트는 남습니다). */
        void unloadLanguage( string_view languageCode );

        /**
         * @brief 로드한 프로젝트에서 그 문화권의 화면에 나오는 글(낡은 번역 · 검토 번역 제외)을 이진 번역 표 바이트로 베이크합니다(쿠킹 단계가 부른다).
         * @return 그 문화권의 글이 하나도 없거나, 두 키의 해시가 같으면(오류 로그) false 입니다.
         */
        [[nodiscard]] bool cookBinaryTable( string_view languageCode, vector<uint8>& outBytes ) const;

        /**
         * @brief 게임 프로젝트를 로드하고(앞의 게임 프로젝트는 언로드합니다) 활성 언어와 폴백 언어를 정합니다. 순서는 명령줄 `-lang`, @p defaultLanguage, 폴백, 아무 언어입니다.
         *        그 프로젝트가 이미 올라 있고 파일이 그대로면 다시 읽지 않습니다(게임 다시 시작).
         * @return 프로젝트가 올라 있으면 true 입니다.
         * @details 언어 기본값은 코드에 두지 않는다 — 게임은 `GameSettings` 의 기본 · 폴백 언어를 넘긴다.
         */
        [[nodiscard]] bool initialize( const AssetID& assetID, string_view defaultLanguage, string_view fallbackLanguage );

        // ------------------------------------------------------------------------------
        // 3) 언어 설정 및 조회
        // ------------------------------------------------------------------------------
        /** @brief 현재 활성 언어를 설정합니다. 언어가 바뀌면 텍스트 버전(revision)을 올리고 등록된 콜백을 부릅니다. */
        bool setCurrentLanguage( string_view languageCode );
        /** @brief 현재 활성 언어 코드를 값으로 반환합니다(락을 놓은 뒤의 참조는 사라진 버퍼를 가리킬 수 있다). */
        string getCurrentLanguage() const;
        /**
         * @brief 게임 기본 언어 — `initialize` 가 고른 언어(명령줄 `-language`, 게임 기본, 폴백 순)입니다. 고르지 않았으면 빈 글입니다.
         * @details 사용자 설정 `language.text` 의 빈 값("게임 기본")이 이 언어로 돌아간다. 다른 언어를 골랐다가 빈 값을 고르면 원래 언어로 돌아와야 한다.
         *          사용자가 고른 언어(`setCurrentLanguage`)는 이 값을 바꾸지 않는다 — 고른 언어가 기본으로 굳으면 "게임 기본" 이 그 언어로 남는다.
         */
        string getStartupLanguage() const;
        /** @brief 그 언어의 텍스트(원문, 번역, 낱개 테이블, 의사 문화권)가 있는지 확인합니다. */
        bool hasLanguage( string_view languageCode ) const;
        /** @brief 고를 수 있는 언어 코드입니다(사전 순). 의사 문화권은 Dev 빌드에서만 들어 있습니다. */
        vector<string> getAvailableLanguages() const;
        /** @brief 지금 문화권의 쓰기 방향입니다(오른쪽에서 왼쪽이면 UI 배치를 뒤집는다). */
        TextDirection getTextDirection() const;
        /** @brief 그 문화권(빈 값이면 지금 문화권)의 폰트 대체 목록입니다. 적힌 것이 없으면 폴백 문화권의 것입니다. */
        vector<string> getFontFallback( string_view languageCode = {} ) const;
        /** @brief 텍스트가 바뀔 때마다(언어 변경, 다시 읽기, 로드) 오르는 버전 번호입니다. UI 는 이 번호가 바뀌면 다시 묻습니다(언리얼 TextRevision). */
        uint32 getTextRevision() const;

        // ------------------------------------------------------------------------------
        // 4) 문자열 조회와 포맷
        // ------------------------------------------------------------------------------
        /**
         * @brief 조회 사슬에서 키를 찾아 보일 글을 돌려줍니다. 어디에도 없으면 빠진 키로 알리고(`Localization.MissingKey`) 키 이름을 돌려줍니다.
         * @details 빈 글로 숨기지 않는다 — 빠진 번역이 화면에서 키로 보여야 고칠 수 있다(언리얼 FText 가 빠진 키를 키 그대로 보이는 것과 같다).
         *          없음을 스스로 다룰 곳은 `findStringByText` 를 쓴다.
         */
        const utf8* getString( const hashed_string& key ) const;
        /**
         * @brief 키를 intern 하지 않고 찾습니다. 없으면 nullptr 이고 빠진 키로 알리지 않습니다.
         * @details 물어보는 텍스트가 키가 아닐 수도 있는 곳(대사 원문 등)에서 쓴다. `hashed_string` 을 만들면 그 텍스트가 intern 아레나에 영구히 남는다.
         *          없을 때 무엇을 보일지(텍스트 그대로 · 원문)는 부르는 쪽이 정한다.
         */
        [[nodiscard]] const utf8* findStringByText( string_view keyText ) const;

        /** @brief 메시지 패턴을 지금 문화권으로 포맷합니다(`TextFormatter`). 오류는 경고로 알리고, 텍스트는 그래도 돌려줍니다. */
        string formatText( string_view pattern, const TextArgumentList& arguments ) const;
        /** @brief 키의 글을 찾아 포맷합니다. 없으면 빠진 키로 알리고 @p pFallbackPattern 을 포맷합니다(부르는 쪽이 정한다 — 숨은 빈 글은 없다). */
        string getFormattedString( const hashed_string& key, const TextArgumentList& arguments, const utf8* pFallbackPattern ) const;

        /** @brief 빠진 키를 기록합니다(처음 한 번 경고). 로드한 텍스트가 하나도 없으면 기록하지 않습니다. `SW_LOCTEXT` 가 부릅니다. */
        void reportMissingKey( string_view key ) const;
        /** @brief 지금까지 빠진 키의 기록입니다. 게임을 시작할 때 비웁니다(`resetGameInstanceState`). */
        const MissingKeyTracker& getMissingKeyTracker() const { return _missingKeys; }

        // ------------------------------------------------------------------------------
        // 5) 언어 변경 이벤트 알림
        // ------------------------------------------------------------------------------
        /**
         * @brief 텍스트가 바뀔 때(언어 변경, 같은 언어의 다시 읽기이며 이때는 두 인자가 같습니다) 부를 콜백을 등록하고 그 구독을 돌려줍니다.
         * @details 구독이 사라지면 뗍니다 — 뗀 뒤에는 다른 스레드의 알림도 그 콜백을 부르지 않습니다(`MulticastDelegate<…, mutex>`). 어느 스레드에서나 부를 수 있습니다.
         *          등록 순서대로 부릅니다. 빈 콜백은 오류 없이 빈 구독입니다.
         */
        [[nodiscard]] Subscription registerLanguageChangedCallback( const LanguageChangedCallback& callback );

    private:
        /** @brief 글을 바꾼 앞뒤의 지금 언어입니다(알림의 두 인자). 언어가 그대로면 둘이 같습니다. */
        struct LanguageChange
        {
            string _oldLanguage;
            string _newLanguage;
        };

        /** @brief `mountProject` 의 본문입니다. @p source 가 무엇을 읽을지 정한다(테스트가 쿠킹본 길을 고른다). */
        [[nodiscard]] FUNCTION( TestCallable )
        bool mountProjectFrom( const AssetID& assetID, LocalizationScope scope, ContentSource source );
        /** @brief 읽은 프로젝트들을 한 번에 올리고(`commitProjects`) 결과를 로그로 남깁니다. */
        [[nodiscard]] bool mountLoadedProjects( vector<MountedLocalizationProject> listIncoming );
        /** @brief 읽은 프로젝트들을 들입니다(올리기 · 다시 읽기) — 키 충돌 검사 · 실행 표 다시 짓기 · 알림이 묶음에 한 번이다. 충돌이 있으면 그 까닭이고 하나도 들이지 않습니다. */
        [[nodiscard]] expected<void> commitProjects( vector<MountedLocalizationProject> listIncoming );
        /** @brief @p incoming 의 항목을 그 언어의 낱개 테이블에 덮습니다. 키 해시가 다른 키와 겹치면 오류를 남기고 false 이며 아무것도 바꾸지 않습니다. */
        [[nodiscard]] bool mergeLooseTable( string_view languageCode, const TranslationTable& incoming );
        /** @brief 게임 범위에 @p assetID 의 프로젝트 하나만 올라 있고 읽으며 기댄 파일이 올릴 때와 같은지입니다(`AssetReadDigest::isCurrent`). */
        [[nodiscard]] bool isGameProjectUnchanged( const AssetID& assetID ) const;
        /** @brief 바뀐 `_projects` 로 조회 표를 다시 짓습니다. 지금 언어가 없으면 @p initialLanguage 를 고릅니다(빈 값이면 고르지 않는다). */
        [[nodiscard]] LanguageChange rebuildLocked( string_view initialLanguage ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 글이 바뀐 뒤의 일을 합니다: 쿠킹된 이진 표를 사슬에 맞추고, 에셋 조건을 맞추고, 텍스트 버전을 올리고, 콜백을 부릅니다. `_mutex` 밖에서 부른다. */
        void publishTextChange( const LanguageChange& change );
        /**
         * @brief 쿠킹본으로 올린 프로젝트의 이진 표를 지금 조회 사슬에 맞춥니다 — 사슬에 든 것은 읽고 빠진 것은 내린 뒤 실행 테이블을 다시 채운다.
         * @details 읽기는 잠금 밖에서 한다(잠금은 잎 잠금). 읽지 못한 표는 오류를 남기고 사슬의 다음 문화권으로 넘어간다.
         */
        void syncCookedTables();
        /** @brief 지금 언어를 엔진의 에셋 조건(`locale` 축)에 적습니다. `_mutex` 밖에서 부른다. */
        void syncLocaleTag() const;
        /** @brief 폴백 언어를 설정합니다. */
        FUNCTION( TestCallable )
        void setFallbackLanguage( string_view languageCode );
        /** @brief 폴백 언어 코드를 값으로 반환합니다. */
        FUNCTION( TestCallable )
        string getFallbackLanguage() const;
        /** @brief 게임 기본 언어를 적습니다. `initialize` 가 고른 언어로 부르고, 프로젝트 없이 언어 표만 올린 테스트가 직접 부릅니다. */
        FUNCTION( TestCallable )
        void setStartupLanguage( string_view languageCode );

    private:
        PROPERTY( NoSave ) ///< 테스트가 잠금을 쥐고 올린 프로젝트를 읽는다(개발 구성 칸)
        mutable spin_lock _mutex;
        PROPERTY( NoSave )
        LocalizationProjectSet _projects SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        LocalizationLookup _lookup   SW_GUARDED_BY( _mutex );
        string _startupLanguage      SW_GUARDED_BY( _mutex ); ///< `initialize` 가 고른 게임 기본 언어(`getStartupLanguage`)
        TimeZoneTable _timeZoneTable SW_GUARDED_BY( _mutex );
        mutable MissingKeyTracker    _missingKeys; ///< 자기 잠금을 가진다 — 조회(const)가 적는다

        atomic<uint32> _textRevision;
        uint32         _syncedModuleProjectGeneration; ///< 마지막 `syncModuleProjects` 가 본 등록 목록의 번호입니다(맞추는 스레드 하나만 읽고 쓴다)
        /// @brief 엔진 서비스로 선 관리자입니다. 따로 지은 관리자(에디터 UI 미리보기 · 도구 · 테스트)가 언어를 바꿔도 엔진 전체의 에셋 조건은 바뀌지 않는다.
        uint8                  _bEngineInstance         : 1;
        uint8                  _bModuleProjectsSynced   : 1; ///< `syncModuleProjects` 가 한 번이라도 맞췄다
        uint8                  _bModuleProjectsComplete : 1; ///< 그 맞추기에서 올리지 못한 등록이 없었다(같은 번호로 다시 부르면 이 결과를 돌려준다 — 오류 로그가 프레임마다 나지 않게)
        [[maybe_unused]] uint8 _reserved                : 5;
        /** @brief 텍스트 바뀜 콜백입니다(`registerLanguageChangedCallback`). 자기 잠금을 가진 스레드 안전 멀티캐스트라 `_mutex` 밖에서 부른다. */
        MulticastDelegate<void( string_view, string_view ), mutex> _onLanguageChanged;

        SW_SUBSYSTEM_SLOT( LocalizationSubsystem, Required, GameVisible );
    };
} // namespace sw

/**
 * @brief 키트 모듈의 현지화 프로젝트를 등록합니다(그 모듈의 .cpp, 파일 범위). @p id 는 정적 이름 조각이고 @p ProjectPathLiteral 은 프로젝트 에셋 id 입니다.
 * @code
 *     SW_LOCALIZATION_PROJECT( Chat, "common/localization/kits/chat/chat.locproject.xml" );
 * @endcode
 */
#define SW_LOCALIZATION_PROJECT( id, ProjectPathLiteral ) SW_STATIC_REGISTRATION( localizationProject, ::sw::LocalizationModuleProject, ::sw::LocalizationModuleProjectAutoRegister, id, ProjectPathLiteral )
