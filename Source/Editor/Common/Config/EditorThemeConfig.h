/**
 * @file EditorThemeConfig.h
 * @brief 에디터 테마의 실행 값입니다. 토큰 파일(`EditorThemeTokens`)을 해석한 값이고, 적용과 조회는 `EditorThemeUtil`(GUI)이 하며, 값은 에디터 서브시스템 `EditorThemeSubsystem` 이 듭니다.
 * @details 색 · 크기의 기본값을 여기 두지 않는다. 원본은 토큰 파일 하나다(두 곳에 두면 한쪽만 고쳐진다). 테마를 읽기 전의 값은 의미가 없다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Config/EditorThemeTokens.h"
#include "Editor/Common/EditorSubsystem.h"

namespace sw
{
    class AssetPaths;
} // namespace sw

namespace sw::editor
{
    struct EditorAppearanceConfig;

    /**
     * @brief 해석한 테마 값입니다. 토큰 파일의 표 둘(`_color` · `_metric`)을 키(`Namespace.Key`) → 값으로 듭니다.
     * @details 키는 `hashed_string` 이다 — 코드의 `SW_THEME_COLOR` · `SW_THEME_METRIC` 이 리터럴을 한 번 intern 해 두고 해시로 찾는다.
     */
    struct EditorThemeConfig
    {
        using ColorMap  = unordered_map<hashed_string, Color, hashed_string::HashFunc>;
        using MetricMap = unordered_map<hashed_string, float32, hashed_string::HashFunc>;

        string _name{};        ///< 토큰 벌 이름(`dark`)
        string _displayName{}; ///< 대화상자에 보이는 이름

        ColorMap  _mapColor{};
        MetricMap _mapMetric{};

        uint8 _bAccentOverridden{ SW_FALSE }; ///< 사용자가 강조색을 바꿨다(설정에 저장한다)
        uint8 _bRadiusOverridden{ SW_FALSE }; ///< 사용자가 둥글기를 바꿨다(설정에 저장한다)

        /** @brief @p key 의 색입니다. 표에 없으면 nullptr 입니다. */
        [[nodiscard]] const Color* findColor( const hashed_string& key ) const
        {
            const auto it = _mapColor.find( key );
            return it != _mapColor.end() ? &it->second : nullptr;
        }
        /** @brief @p key 의 수치입니다. 표에 없으면 nullptr 입니다. */
        [[nodiscard]] const float32* findMetric( const hashed_string& key ) const
        {
            const auto it = _mapMetric.find( key );
            return it != _mapMetric.end() ? &it->second : nullptr;
        }

        /** @brief 이름(대소문자 무시)이 같은 벌입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] static const EditorThemeConfig* findByName( const vector<EditorThemeConfig>& listTheme, string_view name );

        /**
         * @brief 환경설정(@p saved)이 고른 벌에 저장된 덮어쓰기를 얹어 @p outTheme 에 씁니다. 그 이름의 벌이 없으면 false 이고 @p outTheme 는 그대로입니다 — 다른 벌로 대신하지 않습니다.
         * @details 강조색은 세 채널이 모두 있어야 덮어쓴다. 둥글기는 슬라이더마다 따로 본다 — 음수인 칸은 토큰 값을 쓴다.
         */
        [[nodiscard]] static bool buildFromSaved( const vector<EditorThemeConfig>& listTheme, const EditorAppearanceConfig& saved, EditorThemeConfig& outTheme );

        /** @brief 강조색을 덮어씁니다. */
        static void overrideAccent( const Color& accent, EditorThemeConfig& inoutTheme );

        /**
         * @brief 둥글기 슬라이더 셋을 덮어씁니다. 팝업은 창, 스크롤바 · 그랩은 입력 필드를 따릅니다.
         * @details 음수는 0 으로 묶는다. 슬라이더에 손으로 친 음수를 그대로 두면 저장 값의 "덮어쓰지 않음" 과 같아져 다음 기동에 사라진다.
         */
        static void overrideRadius( float32 window, float32 frame, float32 tab, EditorThemeConfig& inoutTheme );

        /** @brief @p theme 의 이름과 덮어쓴 값을 환경설정 칸에 씁니다. 덮어쓰지 않은 값은 `EditorAppearanceConfig::kNotOverridden` 이라, 토큰 파일이 바뀌면 그 값을 따릅니다. */
        static void writeSaved( const EditorThemeConfig& theme, EditorAppearanceConfig& outSaved );
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorThemeSubsystem
     * @brief 지금 적용된 테마 값을 가진 에디터 서브시스템입니다. 조회 · 교체는 `EditorThemeUtil` 이 `editor::findSubsystem<EditorThemeSubsystem>()` 로 합니다.
     */
    class EditorThemeSubsystem final : public EditorSubsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "EditorThemeSubsystem";
        const utf8*                  getSubsystemName() const override { return kSubsystemName; }
        void                         resetToFreshEditor() override
        {
            _listMissingKey.clear();
            _bTokensChanged = SW_TRUE; // 다음 프레임이 설정에 적힌 테마로 다시 적용한다(`editor.theme` 이 바꾼 벌을 되돌린다)
        }

        /** @brief 지금 에디터 범위의 테마입니다. 범위가 없으면 멈춥니다 — 그리는 쪽(테마 View)은 서비스 창구를 보지 않고 이것으로 찾는다. */
        static EditorThemeSubsystem& getActive();

        EditorThemeConfig&       getConfig() { return _config; }
        const EditorThemeConfig& getConfig() const { return _config; }
        /** @brief 폴더에서 읽어 둔 토큰 벌입니다(`EditorThemeUtil` 이 처음 쓸 때 채운다). */
        vector<EditorThemeConfig>& getAvailable() { return _listAvailable; }

        /** @brief DPI 배율입니다(`EditorThemeUtil::setDPIScale`). 테마는 96 DPI 기준 크기로 기록하고, 적용할 때 이 값을 곱한다. 1 이 기본입니다. */
        float32 getDPIScale() const { return _dpiScale; }
        void    setDPIScale( float32 dpiScale ) { _dpiScale = dpiScale; }

        /** @brief 토큰 파일이 바뀌었다고 알립니다(핫 리로드 — 에셋 테이블의 처리기가 부른다). 다음 UI 프레임이 다시 읽는다. */
        void markTokensChanged() { _bTokensChanged = SW_TRUE; }
        /**
         * @brief 핫 리로드가 바뀐 토큰 파일을 알릴 때 부릅니다(에셋 종류 등록의 처리기). 활성 에디터의 테마에 표시를 남기고, 다음 UI 프레임이 모두 다시 읽고 적용합니다.
         * @return 늘 true 입니다(처리했으니 엔진 캐시 리로드는 하지 않는다).
         */
        [[nodiscard]] static bool importChangedTokenFile( const AssetPaths& assetPaths, string_view relativePath ); ///< 임포터 함수 형식(`AssetSourceImporterFunc`)에 맞춘다 — 경로 상태는 쓰지 않는다
        /** @brief 바뀐 토큰이 있었으면 true 를 돌려주고 표시를 지웁니다. */
        bool consumeTokensChanged()
        {
            const bool bChanged = _bTokensChanged == SW_TRUE;
            _bTokensChanged     = SW_FALSE;
            return bChanged;
        }

        /**
         * @brief 지금 테마의 색 토큰 @p key 입니다. 없으면 키마다 한 번 오류를 남기고 자홍색입니다.
         * @details 값 조회라 Model(아이콘 줄 · 비주얼라이저)도 쓴다. 그리는 쪽은 `SW_THEME_COLOR`(`EditorThemeUtil::findColor`)가 여기로 온다(언리얼 FSlateStyleSet::GetColor 자리).
         */
        [[nodiscard]] const Color& findColor( const hashed_string& key );
        /** @brief 지금 테마의 수치 토큰 @p key 입니다(96 DPI 픽셀 · 비율). 없으면 키마다 한 번 오류를 남기고 0 입니다. */
        [[nodiscard]] float32 findMetric( const hashed_string& key );

    private:
        /** @brief 표에 없는 키를 처음 물었으면 true 입니다(오류는 키마다 한 번 남긴다 — 매 프레임 같은 줄로 로그를 덮지 않게). */
        [[nodiscard]] bool markMissingKey( const hashed_string& key )
        {
            for ( const hashed_string& reported : _listMissingKey )
            {
                if ( reported == key )
                    return false;
            }
            _listMissingKey.push_back( key );
            return true;
        }

    private:
        vector<hashed_string>     _listMissingKey{};
        EditorThemeConfig         _config{};
        vector<EditorThemeConfig> _listAvailable{};
        float32                   _dpiScale{ 1.0f };
        uint8                     _bTokensChanged{ SW_FALSE };
    };
} // namespace sw::editor
