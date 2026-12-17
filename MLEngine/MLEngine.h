#pragma once
#include "Common.h"
#include "Win.h"
#include "ThreadPool.h"
#include "Message.h"
#include "TSingle.h"

namespace ML
{
	enum eRT
	{
		DeviceRT = 0,
		LightRT = 1,
		FrontRT = 2,
	};
	//class CVoxelMgr;
	//class CScene;
	class CPlug;
	class CGraphicPlug;
	class CThreadPool;
	class CWorld;
	class CMgr;
	class CInputMgr;
	struct SController;

	extern CWorld* GetWorld();

	class MLENGINE_API CEngine : public TSingle<CEngine>
	{
	public:
		CEngine();
		virtual ~CEngine();
		bool Initialise(const SWindowConfig& config);
		bool UnInitialise();
		bool ProcessMsg(SEvent& e);

		// UE: 对标 WL 的 registerController —— 自定义输入控制器挂到 InputMgr，
		// nOrder 越小越先收到消息；-1 表示追加到末尾。
		void registerController(SController* pController, INT32 nOrder);
		CInputMgr* GetInputMgr() const { return mpInputMgr; }

		void Start();
		void Run(float deltaSeconds);
		bool IsRun();
		bool LoadScene(const std::string& name);
		//void LoadSceneAsync(FOnSceneLoaded func, const std::string& name);
		CWinPlatform& GetPlatform();
			
		template<class F, class... Args>
		auto threadJoin(F&& f, Args&&... args);// ->std::future<typename std::result_of<F(Args...)>::type>;

		template<class F, class... Args>
		void threadDetach(F&& f, Args&&... args);// ->std::future<typename std::result_of<F(Args...)>::type>;		

		template<typename T>
		T* GetPlugs() const;

		template<typename T>
		T* GetMgr() const;

		template<typename T>
		void LoadResourceAsync(const std::string& resourceName) const;

		template<typename T>
		T* LoadResource(const std::string& resourceName) const;
		
		CWorld* GetWorld() const {return mpWorld;}

	private:
		CWorld* mpWorld = nullptr;	
		std::vector<CPlug*> mPlugs;
		std::vector<CMgr*> mMgrs;
		CWinPlatform mPlatform;
		CThreadPool* mpThreadPools = nullptr;
		CInputMgr* mpInputMgr = nullptr;

		// 渲染线程（跑在 CThreadPool 的 worker 上）每帧读它来决定是否继续循环。
		// 停机顺序依赖这个标志，所以它必须是原子的：主线程写、渲染线程读。
		std::atomic<bool> mbRunning{ false };
	};
	inline CEngine* GEngine = nullptr;


	template<typename T>
	T* CEngine::GetPlugs() const
	{
		for (CPlug* plug : mPlugs)
		{
			if (T* p = dynamic_cast<T*>(plug))
			{
				return p;
			}
		}
		return nullptr;
	}

	template<typename T>
	T* CEngine::GetMgr() const
	{
		for (CMgr* mgr : mMgrs)
		{
			if (T* p = dynamic_cast<T*>(mgr))
			{
				return p;
			}
		}
		return nullptr;
	}

	template<class F, class... Args>
	auto CEngine::threadJoin(F&& f, Args&&... args)//->std::future<typename std::result_of<F(Args...)>::type>
	{
		return mpThreadPools->enqueueJoin(std::forward<F>(f), std::forward<Args>(args)...);
	}

	template<class F, class... Args>
	void CEngine::threadDetach(F&& f, Args&&... args)//->std::future<typename std::result_of<F(Args...)>::type>
	{
#ifdef _DEBUG
		if (nullptr != mpThreadPools)
		{
			mpThreadPools->enqueueDetach(std::forward<F>(f), std::forward<Args>(args)...);
		}
#else
		mpThreadPools->enqueueDetach(std::forward<F>(f), std::forward<Args>(args)...);
#endif
	}

}


#define Dev		ML::GEngine->getDevice()
#define GraphicDev	ML::GEngine->getGraphicsDevice();



