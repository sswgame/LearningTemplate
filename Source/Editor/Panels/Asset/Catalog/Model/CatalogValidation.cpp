#include "pch.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogValidation.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Commands/Scene/EditorMapCheck.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 검증이 도는 동안 이 호출의 로더가 남기는 경고 · 오류 줄을 모읍니다. 다른 스레드의 줄이 섞이면 멀쩡한 파일이 실패로 보이므로 추적 id 로 가른다. */
        class CatalogWarningCollector
        {
        public:
            CatalogWarningCollector()
                : _traceID{ LogTraceID::create() }
                , _mutex{}
                , _listWarning{}
                , _subscription{}
            {
                _subscription = Logger::registerGlobalListener( SW_DELEGATE_METHOD( LogWrittenDelegate, &CatalogWarningCollector::onLog, this ) );
            }

            CatalogWarningCollector( const CatalogWarningCollector& )            = delete;
            CatalogWarningCollector& operator=( const CatalogWarningCollector& ) = delete;

            /** @brief 지금 스레드의 로그 문맥에 이 추적 id 를 얹은 값입니다. `LogContext::Scope` 에 넘깁니다. */
            [[nodiscard]] LogContext makeContext() const
            {
                LogContext context = LogContext::getCurrent();
                context._traceID   = _traceID;
                return context;
            }

            vector<string> take()
            {
                scoped_lock<mutex> lock{ _mutex };
                return std::move( _listWarning );
            }

        private:
            void onLog( const LogEntry& entry )
            {
                if ( entry._level != LogLevel::Warning && entry._level != LogLevel::Error )
                    return;
                if ( entry._metadata._context._traceID != _traceID )
                    return;
                scoped_lock<mutex> lock{ _mutex };
                _listWarning.push_back( entry._message );
            }

        private:
            LogTraceID     _traceID;
            mutex          _mutex;
            vector<string> _listWarning;
            Subscription   _subscription; ///< 마지막 멤버라 먼저 풀린다 — 콜백이 만지는 `_mutex` · `_listWarning` 보다 먼저
        };

        /** @brief 맵 검사 "카탈로그 파일" — 창은 연 파일 하나를, 맵 검사는 게임이 싣는 팩과 엔진 팩 전체를 같은 판정으로 본다. 씬이 쓰는 카탈로그가 깨진 것을 플레이 전에 안다. */
        struct CatalogValidationInternal
        {
            static constexpr int32 kOrder = 100;

            static void validateCatalogs( const GameObjectManager& /*manager*/, EditorMapCheckRegistration::Report& outReport )
            {
                vector<string> listWarning;
                for ( const string& assetID : outReport.getPackAssets() )
                {
                    const AssetTypeDesc* pType = AssetTypeRegistry::findSingleMatch( assetID );
                    if ( pType == nullptr )
                        continue; // 카탈로그가 아니거나(0) 종류가 겹치는(스키마 테스트가 잡는다) 파일 — 카탈로그 창의 목록과 같은 규칙
                    const bool bLoaded = CatalogValidation::validate( *pType, assetID, listWarning );
                    for ( const string& warning : listWarning )
                    {
                        outReport.add( bLoaded ? LogLevel::Warning : LogLevel::Error, assetID, warning );
                    }
                    if ( bLoaded == false && listWarning.empty() )
                        outReport.add( LogLevel::Error, assetID, "the catalog could not be loaded" );
                }
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorMapCheckRegistration, CatalogFiles, { "catalog.files", CatalogValidationInternal::kOrder }, &CatalogValidationInternal::validateCatalogs );

    bool CatalogValidation::validate( const AssetTypeDesc& type, string_view assetID, vector<string>& outListWarning )
    {
        return validateWithLoader( SW_DELEGATE_LAMBDA( Delegate<bool()>, [&type, assetID]()
        { return AssetTypeRegistry::validateLoad( type, AssetID{ assetID } ); } ),
                                   outListWarning );
    }

    bool CatalogValidation::validateWithLoader( const Delegate<bool()>& load, vector<string>& outListWarning )
    {
        CatalogWarningCollector collector;
        const LogContext::Scope context{ collector.makeContext() };
        const bool              bLoaded = load();
        outListWarning                  = collector.take();
        return bLoaded;
    }
} // namespace sw::editor
