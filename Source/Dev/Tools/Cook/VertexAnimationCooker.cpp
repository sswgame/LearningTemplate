// 데이터(`*.vertexanimation.xml`, `VertexAnimationCookList`)가 고른 (메시, 클립)을 `.vat` 로 베이크하는 쿠킹 단계입니다.
// 런타임이 처음 쓸 때 베이크하는 길과 같은 함수(`MeshVertexAnimationBaker`)라 결과가 바이트까지 같다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/CookStage.h"
#include "Dev/Tools/Cook/VertexAnimationCookList.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Scene/MeshVertexAnimationBaker.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 목록 하나의 목록 · 메시 · 스켈레톤 읽기를 그 목록의 클립 작업들이 나눠 쓰는 묶음입니다 — 클립마다 같은 메시 · 스켈레톤을 다시 읽고 메시를 다시 짓던 것을 목록마다 한 번으로 줄인다.
         * @details 처음 굽는 클립의 작업 안에서 읽는다(캐시가 맞으면 아무도 안 불러 읽지 않는다). 읽은 입력은 안쪽 작업으로 받아 두었다가 클립마다 작업에 다시 기록한다
         *          (`LocalizationSourceCache` 와 같다). 클립은 작업마다 따로 읽어 그 클립만 입력으로 남긴다.
         */
        struct VertexAnimationSourceCache
        {
            VertexAnimationCookList _list{};
            Skeleton                _skeleton{};
            shared_ptr<Mesh>        _pMesh{};
            vector<CookInput>       _listInput{};
            bool                    _bTried{ false };
            bool                    _bReady{ false };

            /** @brief 목록 @p relativePath 를 읽어 무엇을 구울지 정합니다. 작업 밖의 읽기라 입력을 받아 두었다가 클립 작업마다 기록한다. 못 읽으면 false 입니다. */
            [[nodiscard]] bool loadList( const CookJobDesc& desc, const string& relativePath )
            {
                const CookJob discovery{ desc };
                const bool    bLoaded = _list.loadFromAsset( AssetID{ relativePath } );
                _listInput            = discovery.getInputs();
                return bLoaded;
            }

            /** @brief `loadList` 로 읽은 목록의 클립 하나를 @p outputPath 에 베이크합니다(쿠킹 작업 @p desc 안에서 부른다). 실패하면 오류를 남기고 false 입니다. */
            [[nodiscard]] bool bakeClip( const CookJobDesc& desc, const hashed_string& clipName, const AbsolutePath& outputPath, float32 framesPerSecond )
            {
                if ( _bTried == false )
                {
                    _bTried = true;
                    CookJob readJob{ desc }; // 안쪽 작업이라 읽기가 지금 작업에도 기록된다
                    _bReady = loadSources();
                    for ( const CookInput& input : readJob.getInputs() )
                    {
                        _listInput.push_back( input );
                    }
                }
                CookJob::replayInputs( _listInput );
                if ( _bReady == false )
                    return false;
                // 클립은 쿠킹 작업의 입력으로 기록되도록 이 자리에서 읽는다(공유 캐시를 거치지 않는다 — `CookJob`).
                AnimationClip       clip;
                MeshVertexAnimation animation;
                const bool          bBaked =
                    clip.loadCopyFromAsset( AssetID{ _list.makeClipPath( clipName ) } ) && MeshVertexAnimationBaker::bake( *_pMesh, _skeleton, clip, framesPerSecond, false, animation );
                if ( bBaked == false || animation.saveToFile( outputPath ) == false )
                {
                    SW_LOG_ERROR_ID( "VertexAnimationCooker.VertexAnimationCookFailed", "Vertex animation cook failed for '%#' clip '%#'", _list._meshPath.c_str(), clipName.c_str() );
                    return false;
                }
                return true;
            }

        private:
            /** @brief 목록이 가리키는 메시 · 스켈레톤을 읽습니다. 못 읽으면 오류를 남기고 false 입니다. */
            [[nodiscard]] bool loadSources()
            {
                MeshAssetData meshData;
                if ( MeshAssetFormat::loadFromAsset( _list._meshPath.getAssetID(), meshData ) == false )
                {
                    SW_LOG_ERROR_ID( "VertexAnimationCooker.VertexAnimationCookCould", "Vertex animation cook: could not read mesh '%#'", _list._meshPath.c_str() );
                    return false;
                }
                if ( _skeleton.loadCopyFromAsset( _list._skeletonPath.getAssetID() ) == false )
                {
                    SW_LOG_ERROR_ID( "VertexAnimationCooker.VertexAnimationCookCould2", "Vertex animation cook: could not read skeleton '%#'", _list._skeletonPath.c_str() );
                    return false;
                }
                _pMesh = Mesh::create( MeshCPUAccess::Keep );
                if ( _pMesh->setGeometry( std::move( meshData._listVertex ), std::move( meshData._listIndex ) ) == false )
                    return false;                                                                                    // 읽기가 범위를 봤다 — 여기서 지면 메시가 오류를 남겼다
                return _pMesh->setSkin( std::move( meshData._listSkinVertex ), std::move( meshData._skinBinding ) ); // 메시가 까닭을 남겼다
            }
        };

        struct VertexAnimationCooker
        {
            /**
             * @brief 모든 목록을 베이크합니다. (목록, 클립)마다 작업 하나이고 목록 · 메시 · 스켈레톤 · 클립이 그 입력이다. 읽지 못한 목록과 베이크하지 못한 클립을 실패로 센다.
             * @details 프레임율은 군중 표(`animation_crowd.xml`)와 같아야 런타임 베이크와 같다. 표를 읽지 못했으면 코드 기본값으로 굽지 않고 실패 하나로 센다.
             */
            static CookStageResult cookAll( const CookStageContext& context )
            {
                CookStageResult result;
                if ( context._vertexAnimationFramesPerSecond.has_value() == false )
                {
                    result._failedCount = 1; // 까닭은 군중 표 읽기가 남겼다
                    return result;
                }
                const float32               framesPerSecond = *context._vertexAnimationFramesPerSecond;
                const CookCache&            cookCache       = context._cookCache;
                const AbsolutePath&         cookedDir       = context._cookedDir;
                const CookJobDesc           desc            = CookJobDesc::make( CookerID::VertexAnimation, BitUtil::floatToBits( framesPerSecond ) ); // 설정 해시는 프레임율의 비트 그대로다
                const CookCache::PassResult pass            = cookCache.cookEachSource( CookPassDesc{ context._contentRoot, cookedDir, { VertexAnimationCookList::kExtension } }, [&]( const CookSourceFile& source, CookCache::PassResult& inoutPass )
                {
                    const string& relativePath = source.getAssetID();
                    // 목록은 무엇을 구울지 정하려고 먼저 읽는다. 그 입력은 묶음이 받아 두었다가 클립 작업마다 남긴다. 메시 · 스켈레톤은 처음 굽는 클립에서 한 번 읽는다.
                    VertexAnimationSourceCache mount;
                    if ( mount.loadList( desc, relativePath ) == false )
                    {
                        inoutPass.addFailure();
                        return;
                    }
                    const VertexAnimationCookList& list = mount._list;
                    for ( const hashed_string& clipName : list._listClip )
                    {
                        const string outputID = MeshVertexAnimation::makeCookedPath( list._meshPath, clipName );
                        if ( inoutPass.claimOutput( outputID, relativePath ) == false )
                            continue; // 같은 (메시, 클립)을 다른 목록 · 같은 목록의 다른 줄이 이미 굽는다
                        const AbsolutePath outputPath = cookedDir.join( outputID );
                        inoutPass.addOutput( cookCache.cookFile( desc, outputID, outputPath, [&]
                        {
                            return mount.bakeClip( desc, clipName, outputPath, framesPerSecond ) ? CookOutputResult::Written : CookOutputResult::Failed;
                        } ) );
                    }
                } );
                result._writtenCount                        = pass.report( "Vertex animation cook", context._contentRoot, result._failedCount );
                return result;
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( cookStage, CookStage, CookStageAutoRegister, vertexAnimations, "vertex animations", 300, SW_FALSE, &VertexAnimationCooker::cookAll );
} // namespace sw
