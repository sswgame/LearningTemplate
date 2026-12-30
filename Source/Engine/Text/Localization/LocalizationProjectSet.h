/**
 * @file LocalizationProjectSet.h
 * @brief 올린 로컬라이제이션 프로젝트와 그 위에 덮는 낱개 테이블의 묶음입니다. 읽어 둔 문서만 가지며, 조회할 실행 테이블은 `LocalizationLookup` 이 여기서 짓습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Data/Content/ContentSource.h"
#include "Engine/Text/Localization/LocalizationBinaryTable.h"
#include "Engine/Text/Localization/LocalizationProject.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 프로젝트를 누가 로드했는지 나타냅니다. 게임을 다시 로드해도 엔진 문자열은 남습니다. */
    ENUM()
    enum class LocalizationScope : uint8
    {
        Engine = 0,
        Game,
        Editor, ///< 에디터 UI 문구입니다. 에디터 모듈이 로드하고 언로드하며 배포본에는 없습니다.
        Module, ///< 키트 모듈이 올린 프로젝트입니다(`LocalizationModuleProject`). 모듈이 내려가면 `LocalizationSubsystem::syncModuleProjects` 가 뗀다
    };

    /**
     * @struct MountedLocalizationProject
     * @brief 읽은 로컬라이제이션 프로젝트 하나입니다. 문서와 그 파일 경로를 가집니다.
     * @details 번역은 화면에 나오는 것(`TranslationState::Current`)만 남긴다. 낡은 · 검토 · 원문 없는 번역을 읽을 때 빼므로 실행 테이블과 쿠킹은 다시 가리지 않는다.
     */
    struct SW_API MountedLocalizationProject
    {
        LocalizationProject                  _project;
        string                               _projectPath;
        vector<string>                       _listFilePath;      ///< 프로젝트, 원문 테이블, 번역 테이블의 경로입니다(있든 없든 포함하며, 새로 생긴 번역 테이블도 다시 읽습니다).
        map<string, SourceTextEntry>         _mapSource;         ///< 원문 테이블들을 합친 것입니다.
        vector<TranslationTable>             _listTranslation;   ///< 화면에 나오는 번역만 남긴 테이블입니다.
        vector<string>                       _listCookedCulture; ///< 쿠킹본으로 올렸으면 쿠킹된 문화권(`collectCookedCultures`), 소스로 올렸으면 비었다
        map<string, LocalizationBinaryTable> _mapCookedTable;    ///< 쿠킹본으로 올린 프로젝트의 읽은 이진 표 — 조회 사슬에 든 문화권만
        AssetReadDigest                      _readDigest{};      ///< 읽으며 기댄 파일(프로젝트 · 원문 표 · 번역 표, 없던 번역 표 포함)입니다. 다시 올릴 때 그대로면 해석하지 않는다
        LocalizationScope                    _scope{ LocalizationScope::Game };

        /**
         * @brief 프로젝트 파일 세트를 읽습니다. @p source 가 소스면 원문 · 번역 테이블까지, 쿠킹본이면 프로젝트 파일만 읽고 쿠킹된 문화권을 적습니다.
         * @return 프로젝트 · 원문 테이블 · 있는 번역 테이블 가운데 하나라도 읽지 못하면 오류를 남기고 nullopt 입니다.
         * @details 프로젝트 · 표는 id 없이 글로 읽는다(`AssetComposer` 의 덮어쓰기 층을 얹지 않는다). 글의 덮어쓰기는 키 단위로 프로젝트 차례와 낱개 표가,
         *          다시 읽기는 `_listFilePath` 가 맡고, 쿠킹본은 이진 표라 XML 층이 걸릴 자리가 없다(언리얼 .locres 우선순위 · Godot TranslationServer 와 같은 꼴).
         */
        [[nodiscard]] static optional<MountedLocalizationProject> loadFromAsset( const AssetID& assetID, LocalizationScope scope, ContentSource source );

        /** @brief 올릴 때 서로를 바꾸는 사이인지입니다(이름이나 프로젝트 파일이 같다). */
        bool isSameProject( const MountedLocalizationProject& other ) const { return _project._name == other._project._name || _projectPath == other._projectPath; }

    private:
        [[nodiscard]] bool readProjectFile( const AssetID& assetID );
        [[nodiscard]] bool readSourceTables();
        [[nodiscard]] bool readTranslations();
    };

    /**
     * @class LocalizationProjectSet
     * @brief 올린 프로젝트(올린 순서)와 문화권별 낱개 테이블을 가집니다. 들어오는 키의 해시 충돌 검사와 바꾸기를 한 함수에서 끝냅니다.
     * @details 잠금을 모른다. `LocalizationSubsystem` 이 `SW_GUARDED_BY` 로 들고 있어 고치는 메서드는 배타 잠금, const 메서드는 공유 잠금 아래에서만 부를 수 있다.
     *          실행 표는 해시로만 열려 "같은 64 비트 해시, 다른 키" 가 들어오면 나중 것이 조용히 이긴다. 그래서 들이기 전에 키 전체를 검사하고 지면 아무것도 바꾸지 않는다.
     *          쿠킹된 이진 표는 키 글이 없어 쿠킹 때 검사한다(`LocalizationBinaryTable::setText`).
     */
    class SW_API LocalizationProjectSet
    {
    public:
        /**
         * @struct CookedTableRead
         * @brief 조회 사슬에 새로 든 문화권의 이진 표 읽기 하나입니다. 목록은 잠금 안에서 만들고 읽기(`load`)는 잠금 밖에서 합니다.
         */
        struct SW_API CookedTableRead
        {
            string                  _projectName;
            string                  _projectPath;
            string                  _culture;
            string                  _tablePath;
            LocalizationBinaryTable _table; ///< 읽지 못했으면 문화권이 비어 있다

            /** @brief 이진 표를 읽습니다. 읽지 못하면 오류를 남기고 `_table` 을 비워 둡니다(조회는 사슬의 다음 문화권으로 넘어간다). */
            void load();
        };

        /**
         * @param pKeyHash 충돌 검사의 키 해시입니다. 실행은 늘 기본값이고, 실제 64 비트 충돌은 만들 수 없어 테스트만 바꿔 검사가 지는 길을 지나간다. 실행 표의 해시는 이것과 상관없다.
         */
        explicit LocalizationProjectSet( LocalizationKeyIndex::KeyHashFunction pKeyHash = &LocalizationKeyIndex::computeHash );

        /** @brief 프로젝트들을 한 번에 올립니다. 같은 프로젝트(`isSameProject`)는 그 자리에서 바꾸고 새것은 끝에 더합니다. 키 해시가 겹치면 그 까닭이고 하나도 올리지 않습니다. */
        [[nodiscard]] expected<void> addProjects( vector<MountedLocalizationProject> listIncoming );
        /** @brief 그 범위의 프로젝트를 뺍니다. 뺀 것이 있으면 true 입니다. */
        [[nodiscard]] bool removeProjects( LocalizationScope scope );
        /** @brief `Module` 범위에서 @p listRegisteredPath 에 없는 프로젝트(내려간 모듈의 것)를 뺍니다. 뺀 것이 있으면 true 입니다. */
        [[nodiscard]] bool removeUnregisteredModuleProjects( const vector<string>& listRegisteredPath );
        /** @brief @p listRegisteredPath 가운데 `Module` 범위에 아직 올리지 않은 경로입니다. */
        vector<string> collectUnmountedModulePaths( const vector<string>& listRegisteredPath ) const;

        /** @brief @p incoming 의 항목을 문화권 @p culture 의 낱개 테이블에 덮습니다. 키 해시가 다른 키와 겹치면 그 까닭이고 아무것도 바꾸지 않습니다. */
        [[nodiscard]] expected<void> addLooseTable( const string& culture, const TranslationTable& incoming );
        /** @brief 문화권의 낱개 테이블을 뺍니다. 없으면 false 입니다. */
        [[nodiscard]] bool removeLooseTable( const string& culture );

        /** @brief 이진 표가 @p listLookupCulture 와 이미 맞으면 nullopt, 아니면 새로 읽을 표입니다(내릴 표만 있으면 빈 목록). */
        optional<vector<CookedTableRead>> collectCookedReads( const vector<string>& listLookupCulture ) const;
        /** @brief 읽은 이진 표를 제 프로젝트에 넣고, @p listLookupCulture 밖의 표는 내립니다(메모리는 사슬만큼). 그 사이 바뀐 프로젝트의 표는 버립니다. */
        void applyCookedReads( vector<CookedTableRead> listRead, const vector<string>& listLookupCulture );

        const vector<MountedLocalizationProject>& getProjects() const { return _listProject; }
        const map<string, TranslationTable>&      getLooseTables() const { return _mapLooseTable; }
        /** @brief 올린 프로젝트도 낱개 테이블도 없는지입니다. */
        bool empty() const { return _listProject.empty() && _mapLooseTable.empty(); }
        /** @brief 그 에셋이 프로젝트, 원문 테이블, 번역 테이블인 올린 프로젝트입니다. 없으면 nullptr 입니다. */
        const MountedLocalizationProject* findProjectByFile( string_view assetPath ) const;
        /** @brief 문화권의 원문과 번역을 @p inoutTable 에 더합니다(쿠킹). 두 키의 해시가 같으면 그 까닭입니다. */
        [[nodiscard]] expected<void> appendCultureTexts( string_view culture, LocalizationBinaryTable& inoutTable ) const;

    private:
        /** @brief 올린 것에 들어올 것을 더한 키 전체에서 "같은 해시, 다른 키" 를 찾습니다. @p listIncoming 이 바꿀 프로젝트는 건너뜁니다. */
        [[nodiscard]] expected<void> validateKeyHashes( span<const MountedLocalizationProject> listIncoming, const TranslationTable* pIncomingLoose ) const;

    private:
        vector<MountedLocalizationProject>    _listProject;
        map<string, TranslationTable>         _mapLooseTable;
        LocalizationKeyIndex::KeyHashFunction _pKeyHash;
    };
} // namespace sw
