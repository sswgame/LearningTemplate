/**
 * @file AudioReloadAdapter.cpp
 * @brief 오디오 서비스가 가진 데이터 파일(믹서 그래프 · 이벤트 라이브러리 · 소리 그래프)을 에셋 캐시 레지스트리에 노출하는 리로드 어댑터입니다.
 *        에디터 핫 리로드가 다른 에셋과 같은 경로로 다시 읽게 합니다. 이 파일 밖에서 이름으로 부르는 곳이 없어 헤더 없이 등록만 한다.
 * @details 오디오를 짓지 않는 전용 서버는 이 폴더(`Client/`)도 짓지 않는다. 어댑터는 상태가 없다 — 데이터는 서비스가 가지고, 바뀐 파일을 서비스에 넘긴다.
 *          `clear()` 는 아무것도 비우지 않는다 — 캐시 비우기(재초기화)가 소리 데이터를 지우면 안 되고 수명은 서비스가 정한다.
 */
#include "pch.h"

#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/Asset/AudioEventLibrary.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/Graph/AudioGraphDef.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAudioReloadField{};
        template <>
        constexpr PrivateField<&AudioSubsystem::_mixerPath> kAudioReloadField<struct MixerPath>{};

        /**
         * @class AudioReloadAdapter
         * @brief 오디오 데이터 파일(`*.audiomixer.xml`, `*.audioevents.xml`)의 어댑터입니다. 그래프와 라이브러리는 `AudioSubsystem` 가 가집니다.
         * @details 에디터의 핫 리로드 경로 표가 이 접미사를 "경로를 든 캐시가 읽는다" 경로로 돌리면 `isCached` 를 아는 이 캐시가 받는다.
         */
        class AudioReloadAdapter final : public AssetCacheBase
        {
        public:
            /** @brief 조회가 없는 어댑터라 적중 · 실패를 세지 않습니다(`AssetCacheBase::Tracking::uncounted`). */
            AudioReloadAdapter()
                : AssetCacheBase{ AssetCacheBase::Tracking::uncounted( "adapter without lookups - the audio service owns the data" ) }
            {
            }

            /** @brief 레지스트리의 종류 이름("AudioData")입니다. */
            const utf8* getAssetTypeName() const override { return "AudioData"; }

            /** @brief 그 경로가 지금 쓰는 믹서 그래프나 이벤트 라이브러리의 파일이면 true 입니다. */
            bool isCached( string_view relativePath ) const override
            {
                const AudioSubsystem* pAudio = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>();
                return pAudio != nullptr && findDataFile( *pAudio, relativePath ).isFound();
            }

            /**
             * @brief 그 파일을 다시 읽어 바꿉니다. 읽기나 검사에 실패하면 읽은 쪽이 오류로 남기고 지금 것을 그대로 씁니다.
             * @details 이벤트 라이브러리는 처음 올린 이름으로 바꾼다 — 쿨다운과 순서 커서는 이름으로 이어지고 재생 중인 인스턴스 · 보이스는 끝까지 옛 것을 쓴다.
             */
            [[nodiscard]] ReloadResult reload( const AssetID& assetID )
            {
                AudioSubsystem* const pAudio = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>();
                if ( pAudio == nullptr )
                    return ReloadResult::NotTracked;
                const ScopedMemoryTag memoryScope{ AudioSubsystem::kSubsystemMemoryTag }; // 다시 읽은 그래프 · 보이스 칸은 오디오 줄이다
                const DataFile        file   = findDataFile( *pAudio, assetID.view() );
                AudioEngine&          engine = pAudio->getEngine();
                if ( file.isFound() == false )
                    return ReloadResult::NotTracked;
                bool bReloaded = false;
                if ( file._graphPath.empty() == false )
                {
                    bReloaded = engine.getClipCache().reloadClip( file._graphPath );
                }
                else if ( file._bMixer )
                {
                    AudioMixerDef mixerDesc;
                    bReloaded = mixerDesc.loadFromAsset( assetID ) && engine.loadMixer( mixerDesc );
                }
                else
                {
                    const shared_ptr<AudioEventLibrary> pLibrary = make_shared<AudioEventLibrary>();
                    bReloaded                                    = pLibrary->loadFromAsset( assetID ) && engine.loadEventLibrary( file._libraryName, pLibrary );
                }
                if ( bReloaded == false )
                    return ReloadResult::Failed;
                SW_LOG_INFO_ID( "AudioReloadAdapter.DataFileReloaded", "오디오 데이터 파일을 다시 읽음(나고 있는 소리는 앞의 것으로 끝난다): %#", assetID.view() );
                return ReloadResult::Reloaded;
            }

            /** @brief 서비스가 들고 있는 데이터 파일 수의 하한(믹서 그래프가 파일이면 1)입니다. */
            size_t getCachedCount() const override
            {
                const AudioSubsystem* pAudio = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>();
                return pAudio != nullptr && kAudioReloadField<MixerPath>.read( *pAudio ).empty() == false ? 1u : 0u;
            }

            /** @brief 데이터는 오디오 서비스 가 쥐어 덧붙일 줄이 없습니다(그 몫은 메모리 태그 표에 있다). */
            void collectMemoryEntries( vector<AssetMemoryEntry>& /*outListEntry*/ ) const override {}

            /** @brief 아무것도 하지 않습니다(파일 설명). */
            void clear() override {}

        private:
            /** @brief 바뀐 파일이 가리키는 오디오 데이터입니다. 셋 가운데 하나만 찬다(오디오가 쓰는 파일이 아니면 모두 비어 있다). */
            struct DataFile
            {
                hashed_string _graphPath{};   ///< 클립 캐시가 읽어 둔 소리 그래프의 경로
                hashed_string _libraryName{}; ///< 엔진이 이벤트 라이브러리를 올린 이름
                bool          _bMixer{ false };

                bool isFound() const { return _bMixer || _graphPath.empty() == false || _libraryName.empty() == false; }
            };

            /** @brief 경로 @p assetPath 가 지금 쓰는 오디오 데이터의 파일인지 찾습니다. 바뀐 파일마다 묻는 길이라 모르는 경로로 이름을 intern 하지 않습니다. */
            static DataFile findDataFile( const AudioSubsystem& audio, string_view assetPath )
            {
                DataFile file;
                if ( audio.isInitialized() == false || assetPath.empty() )
                    return file;
                const string&         mixerPath = kAudioReloadField<MixerPath>.read( audio );
                const AudioClipCache& clipCache = audio.getEngine().getClipCache();
                // 소리 그래프는 이벤트가 클립처럼 고르므로 클립 캐시가 읽어 둔 것만 다시 읽는다(아직 재생하지 않은 그래프는 처음 재생할 때 새로 읽힌다).
                if ( StringUtil::endsWith( assetPath, AudioGraphDef::kExtension, TextCase::IgnoreCase ) && clipCache.tryGetReadyPath( assetPath, file._graphPath ) )
                    return file;
                file._bMixer = mixerPath.empty() == false && PathUtil::isSameAssetID( mixerPath, assetPath );
                if ( file._bMixer == false )
                    (void)audio.getEngine().tryGetEventLibraryName( assetPath, file._libraryName ); // 없으면 이름이 비어 남는다
                return file;
            }
        };
    } // namespace

    SW_BUILT_IN_ASSET_CACHE( AudioReloadAdapter, AudioReloadAdapter );
} // namespace sw
