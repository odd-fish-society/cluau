#include "Jobs.h"
#include "Debugger.h"
#include "Profile.h"
#include "Std.h"

#include "lua.h"
#include "lualib.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace cluau::runtime::detail {

	namespace {

		constexpr const char* kTasksRegistry = "_cluau_task_threads"; // @std/task's tasks, by thread
		constexpr const char* kRunUntilRegistry = "_cluau_task_run_until_job";
		constexpr const char* kOwnerRegistry = "_cluau_jobs_owner"; // the runtime's number (Owner)

		int g_Marker = 0; // its address marks a yield that waits on a job

		struct Job
		{
			// The runtime whose script waits on it (a number of its own, never
			// reused): the jobs are the process's, and pending() counts a
			// runtime's own (a worker's tasks do not wait on its parent's).
			uint64_t Owner = 0;
			bool Done = false;
			// A job with no thread (Hold): done when Release says, or, when
			// the runtime waits on nothing but such jobs (none of them can
			// be done then), with `Stuck` as its results.
			bool Held = false;
			JobResult Result;
			JobResult Stuck;
			JobUnclaimed Unclaimed; // when nothing takes the results
			// Set when the runtime that owns the job closes: its work, still
			// running, stops at its next look (InterruptPending).
			std::shared_ptr<std::atomic<bool>> Stop = std::make_shared<std::atomic<bool>>(false);
		};

		struct Jobs
		{
			std::mutex Mutex;
			std::condition_variable Finished;
			std::map<int, std::shared_ptr<Job>> All;
			int Next = 1;
			unsigned Completed = 0; // bumps on each finish (wait's wake-up; wraps)
			uint64_t Owners = 0;    // the last runtime's number
		};

		// Never destroyed: a job's thread is detached and can still be
		// finishing (and notifying) while the process exits.
		Jobs& State()
		{
			static Jobs* jobs = new Jobs;
			return *jobs;
		}

		// On a job's thread: the stop of the job it runs.
		thread_local const std::atomic<bool>* t_JobStop = nullptr;

		// The threads jobs run on. A job can block for as long as it likes
		// (a sleep, a read of a pipe nothing writes to), and one job can be
		// waiting for another (a read of a child's output and the write of
		// its input), so a job never waits for a thread: one is started
		// whenever none is free. A thread that finishes its job waits a
		// while for the next before it ends, so a script making many short
		// calls does not start a thread for each.
		class Threads
		{
		public:
			void Run(std::function<void()> work)
			{
				{
					std::lock_guard<std::mutex> lock(m_Mutex);
					if (m_Idle > 0)
					{
						m_Idle--; // that one's: it takes the next in the queue
						m_Queue.push_back(std::move(work));
						m_Wake.notify_one();
						return;
					}
				}
				Start(new std::function<void()>(std::move(work)));
			}

		private:
			// Big enough for what a job does (a TLS handshake, a download, a
			// program's start) and far less than the 8 MiB Linux gives each
			// new thread: a server waiting on thousands of connections has a
			// thread for each.
			static constexpr size_t kStack = 1024 * 1024;
			static constexpr size_t kMaxIdle = 16;
			static constexpr auto kLinger = std::chrono::seconds(10);

			std::mutex m_Mutex;
			std::condition_variable m_Wake;
			std::deque<std::function<void()>> m_Queue;
			size_t m_Idle = 0;

			void Start(std::function<void()>* first)
			{
#if defined(_WIN32)
				HANDLE thread = CreateThread(nullptr, kStack, &Threads::Body, first, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
				if (thread == nullptr)
				{
					delete first;
					throw std::runtime_error("the system could not start a thread");
				}
				CloseHandle(thread);
#else
				pthread_attr_t attributes;
				pthread_attr_init(&attributes);
				pthread_attr_setstacksize(&attributes, kStack);
				pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
				pthread_t thread;
				const int failed = pthread_create(&thread, &attributes, &Threads::Body, first);
				pthread_attr_destroy(&attributes);
				if (failed != 0)
				{
					delete first;
					throw std::runtime_error("the system could not start a thread");
				}
#endif
			}

			// The next job for a thread that finished one; false when none
			// came in time (or enough threads wait already): it ends.
			bool Next(std::function<void()>& work)
			{
				std::unique_lock<std::mutex> lock(m_Mutex);
				if (m_Idle >= kMaxIdle)
					return false;
				m_Idle++;
				const auto until = std::chrono::steady_clock::now() + kLinger;
				while (m_Queue.empty())
				{
					if (m_Wake.wait_until(lock, until) == std::cv_status::timeout && m_Queue.empty())
					{
						m_Idle--;
						return false;
					}
				}
				// Run counted this thread out when it queued the job.
				work = std::move(m_Queue.front());
				m_Queue.pop_front();
				return true;
			}

#if defined(_WIN32)
			static DWORD WINAPI Body(void* data)
#else
			static void* Body(void* data)
#endif
			{
				std::function<void()> work;
				{
					std::unique_ptr<std::function<void()>> first(static_cast<std::function<void()>*>(data));
					work = std::move(*first);
				}
				do
				{
					work();
					work = nullptr;
				} while (Pool().Next(work));
				return 0;
			}

		public:
			static Threads& Pool()
			{
				static Threads* threads = new Threads; // never destroyed, as State()
				return *threads;
			}
		};

		// The error a job's work threw (out of memory, a thread that could
		// not be made), raised on the script's thread instead.
		JobResult Failed(std::string message)
		{
			return [message = std::move(message)](lua_State* L) -> int {
				luaL_error(L, "%s", message.c_str());
				return 0;
			};
		}

		// The runtime's number: given on its first job.
		uint64_t OwnerOf(lua_State* L)
		{
			lua_getfield(L, LUA_REGISTRYINDEX, kOwnerRegistry);
			uint64_t owner = lua_isnumber(L, -1) ? (uint64_t)lua_tonumber(L, -1) : 0;
			lua_pop(L, 1);
			if (owner == 0)
			{
				{
					Jobs& jobs = State();
					std::lock_guard<std::mutex> lock(jobs.Mutex);
					owner = ++jobs.Owners;
				}
				lua_pushnumber(L, (double)owner);
				lua_setfield(L, LUA_REGISTRYINDEX, kOwnerRegistry);
			}
			return owner;
		}

		// The runtime's job `id` (null when there is none: done and taken,
		// dropped, or another runtime's). Called with the lock held.
		std::shared_ptr<Job> Find(Jobs& jobs, uint64_t owner, int id)
		{
			auto it = jobs.All.find(id);
			return it != jobs.All.end() && it->second->Owner == owner ? it->second : nullptr;
		}

		int Add(std::shared_ptr<Job> job)
		{
			Jobs& jobs = State();
			std::lock_guard<std::mutex> lock(jobs.Mutex);
			const int id = jobs.Next++;
			if (jobs.Next <= 0)
				jobs.Next = 1; // wrapped
			jobs.All[id] = std::move(job);
			return id;
		}

		void Finish(Job& job, JobResult result)
		{
			Jobs& jobs = State();
			{
				std::lock_guard<std::mutex> lock(jobs.Mutex);
				if (job.Done)
					return;
				job.Result = std::move(result);
				job.Done = true;
				jobs.Completed++;
			}
			jobs.Finished.notify_all();
		}

		int Start(lua_State* L, JobWork work, JobUnclaimed unclaimed)
		{
			auto job = std::make_shared<Job>();
			job->Owner = OwnerOf(L);
			job->Unclaimed = std::move(unclaimed);
			const int id = Add(job);
			try
			{
				Threads::Pool().Run([job, work = std::move(work)] {
					t_JobStop = job->Stop.get();
					JobResult result;
					try
					{
						result = work();
					}
					catch (const std::bad_alloc&)
					{
						result = Failed("not enough memory");
					}
					catch (const std::exception& e)
					{
						result = Failed(e.what());
					}
					catch (...)
					{
						result = Failed("the work failed");
					}
					t_JobStop = nullptr;
					Finish(*job, std::move(result));
				});
			}
			catch (...)
			{
				// No thread: the job would never finish.
				Jobs& jobs = State();
				std::lock_guard<std::mutex> lock(jobs.Mutex);
				jobs.All.erase(id);
				throw;
			}
			return id;
		}

		// Drops the runtime's job (its thread finishes on its own); what it
		// got, or will get, goes back where it came from.
		void Drop(uint64_t owner, int id)
		{
			Jobs& jobs = State();
			JobUnclaimed unclaimed;
			{
				std::lock_guard<std::mutex> lock(jobs.Mutex);
				const std::shared_ptr<Job> job = Find(jobs, owner, id);
				if (!job)
					return;
				unclaimed = std::move(job->Unclaimed);
				jobs.All.erase(id);
			}
			if (unclaimed)
				unclaimed();
		}

		// The job's results, pushed (waiting for it, if it is not done).
		int Take(lua_State* L, int id)
		{
			Jobs& jobs = State();
			const uint64_t owner = OwnerOf(L);
			std::shared_ptr<Job> job;
			{
				std::unique_lock<std::mutex> lock(jobs.Mutex);
				job = Find(jobs, owner, id);
				if (!job)
				{
					lock.unlock();
					luaL_error(L, "no such job (%d)", id);
				}
				jobs.Finished.wait(lock, [&] { return job->Done; });
				jobs.All.erase(id);
			}
			return job->Result(L);
		}

		bool IsTask(lua_State* L)
		{
			lua_getfield(L, LUA_REGISTRYINDEX, kTasksRegistry);
			if (!lua_istable(L, -1))
			{
				lua_pop(L, 1);
				return false;
			}
			lua_pushthread(L);
			lua_rawget(L, -2);
			const bool task = !lua_isnil(L, -1);
			lua_pop(L, 2);
			return task;
		}

		// A job id from a script (@std/_jobs is a module like the others).
		int JobId(lua_State* L, int index)
		{
			const double id = luaL_checknumber(L, index);
			return id >= 1 && id <= 2147483647.0 ? (int)id : 0;
		}

		int JobsDone(lua_State* L)
		{
			const int id = JobId(L, 1);
			const uint64_t owner = OwnerOf(L);
			Jobs& jobs = State();
			std::lock_guard<std::mutex> lock(jobs.Mutex);
			const std::shared_ptr<Job> job = Find(jobs, owner, id);
			lua_pushboolean(L, !job || job->Done);
			return 1;
		}

		int JobsPending(lua_State* L)
		{
			const uint64_t owner = OwnerOf(L);
			Jobs& jobs = State();
			std::lock_guard<std::mutex> lock(jobs.Mutex);
			int pending = 0;
			for (const auto& [id, job] : jobs.All)
				pending += job->Done || job->Owner != owner ? 0 : 1;
			lua_pushinteger(L, pending);
			return 1;
		}

		// How many jobs have finished so far: a later wait(seconds, since)
		// returns at once when one has finished since.
		int JobsCompleted(lua_State* L)
		{
			Jobs& jobs = State();
			std::lock_guard<std::mutex> lock(jobs.Mutex);
			lua_pushnumber(L, (double)jobs.Completed);
			return 1;
		}

		// The runtime waits with no limit and nothing but held jobs are
		// pending: none of them can be done (what would release them runs
		// on this thread), so they end with their `Stuck` results. True when
		// there were some. Called with the lock held.
		bool ReleaseStuck(Jobs& jobs, uint64_t owner)
		{
			std::vector<Job*> held;
			for (const auto& [id, job] : jobs.All)
			{
				if (job->Done || job->Owner != owner)
					continue;
				if (!job->Held)
					return false;
				held.push_back(job.get());
			}
			for (Job* job : held)
			{
				job->Result = std::move(job->Stuck);
				job->Done = true;
				jobs.Completed++;
			}
			return !held.empty();
		}

		// Until a job finishes (after `since`, a count from completed(); none:
		// from the call on), or `seconds` pass (none, or too many to count:
		// no limit); a Ctrl-C stops the wait.
		int JobsWait(lua_State* L)
		{
			const double seconds = luaL_optnumber(L, 1, HUGE_VAL);
			if (!(seconds > 0)) // none left (or NaN)
				return 0;
			// A count completed() gave (it wraps at 2^32); anything else
			// waits from the call on.
			bool given = false;
			unsigned since = 0;
			if (!lua_isnoneornil(L, 2))
			{
				const double count = luaL_checknumber(L, 2);
				if (count >= 0 && count < 4294967296.0)
				{
					since = (unsigned)count;
					given = true;
				}
			}
			const bool limited = seconds < 1e9;
			const auto until = std::chrono::steady_clock::now() +
				std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(limited ? seconds : 0));
			const uint64_t owner = OwnerOf(L);
			Jobs& jobs = State();
			std::unique_lock<std::mutex> lock(jobs.Mutex);
			const unsigned seen = given ? since : jobs.Completed;
			while (jobs.Completed == seen)
			{
				if (!limited && ReleaseStuck(jobs, owner))
					break;
				auto step = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
				if (limited && until < step)
					step = until;
				jobs.Finished.wait_until(lock, step);
				if (InterruptPending())
				{
					lock.unlock();
					RaiseIfInterrupted(L);
					return 0;
				}
				lock.unlock();
				DebugWaiting(L); // a debugger's requests are read meanwhile
				lock.lock();
				if (limited && std::chrono::steady_clock::now() >= until)
					break;
			}
			return 0;
		}

		int JobsForget(lua_State* L)
		{
			Drop(OwnerOf(L), JobId(L, 1));
			return 0;
		}

		int JobsRegister(lua_State* L)
		{
			luaL_checktype(L, 1, LUA_TTABLE);
			luaL_checktype(L, 2, LUA_TFUNCTION);
			lua_pushvalue(L, 1);
			lua_setfield(L, LUA_REGISTRYINDEX, kTasksRegistry);
			lua_pushvalue(L, 2);
			lua_setfield(L, LUA_REGISTRYINDEX, kRunUntilRegistry);
			return 0;
		}

	} // namespace

	int Await(lua_State* L, JobWork work, JobUnclaimed unclaimed)
	{
		lua_getfield(L, LUA_REGISTRYINDEX, kRunUntilRegistry);
		const bool tasks = lua_isfunction(L, -1);
		if (!tasks && DebuggerAttached(L))
		{
			// Under the debugger the call runs on a job's thread while this
			// one reads the editor's requests (a pause, breakpoints, the end).
			lua_pop(L, 1);
			const uint64_t owner = OwnerOf(L);
			const int id = Start(L, std::move(work), std::move(unclaimed));
			Jobs& jobs = State();
			for (;;)
			{
				{
					std::unique_lock<std::mutex> lock(jobs.Mutex);
					const std::shared_ptr<Job> job = Find(jobs, owner, id);
					if (!job || jobs.Finished.wait_for(lock, std::chrono::milliseconds(100), [&] { return job->Done; }))
						break;
				}
				try
				{
					DebugWaiting(L);
				}
				catch (...)
				{
					Drop(owner, id); // its thread finishes on its own
					throw;
				}
			}
			return Take(L, id);
		}
		if (!tasks || (IsTask(L) && !lua_isyieldable(L)))
		{
			lua_pop(L, 1);
			JobResult finish = work();
			SampleBlocking(L); // the profiler's sample, with the calling line
			return finish(L);
		}
		const int id = Start(L, std::move(work), std::move(unclaimed));
		if (IsTask(L))
		{
			lua_pop(L, 1);
			lua_pushlightuserdata(L, &g_Marker);
			lua_pushinteger(L, id);
			return lua_yield(L, 2);
		}
		// The script's own code: the tasks run until the job is done. A
		// task's error (or a Ctrl-C) can end that wait: the job is dropped
		// then, or each later wait would find it done and return at once.
		lua_pushinteger(L, id);
		if (lua_pcall(L, 1, 0, 0) != LUA_OK)
		{
			Drop(OwnerOf(L), id);
			lua_error(L);
		}
		return Take(L, id);
	}

	int AwaitContinue(lua_State* L, int)
	{
		// @std/task resumes the task with the job's id.
		return Take(L, (int)luaL_checkinteger(L, -1));
	}

	bool CanHold(lua_State* L)
	{
		lua_getfield(L, LUA_REGISTRYINDEX, kRunUntilRegistry);
		const bool tasks = lua_isfunction(L, -1);
		lua_pop(L, 1);
		return tasks && IsTask(L) && lua_isyieldable(L);
	}

	int Hold(lua_State* L, JobResult stuck)
	{
		auto job = std::make_shared<Job>();
		job->Owner = OwnerOf(L);
		job->Held = true;
		job->Stuck = std::move(stuck);
		return Add(std::move(job));
	}

	int AwaitHeld(lua_State* L, int id)
	{
		lua_pushlightuserdata(L, &g_Marker);
		lua_pushinteger(L, id);
		return lua_yield(L, 2);
	}

	void Release(int id) noexcept
	{
		Jobs& jobs = State();
		std::shared_ptr<Job> job;
		{
			std::lock_guard<std::mutex> lock(jobs.Mutex);
			auto it = jobs.All.find(id);
			if (it == jobs.All.end())
				return;
			job = it->second;
		}
		try
		{
			Finish(*job, [](lua_State*) { return 0; });
		}
		catch (...)
		{
			// No memory for the result: the job stays held, and ends as
			// stuck if nothing else can run.
		}
	}

	void ForgetJobs(lua_State* L)
	{
		lua_getfield(L, LUA_REGISTRYINDEX, kOwnerRegistry);
		const uint64_t owner = lua_isnumber(L, -1) ? (uint64_t)lua_tonumber(L, -1) : 0;
		lua_pop(L, 1);
		if (owner == 0)
			return; // it never had a job
		std::vector<JobUnclaimed> unclaimed;
		{
			Jobs& jobs = State();
			std::lock_guard<std::mutex> lock(jobs.Mutex);
			for (auto it = jobs.All.begin(); it != jobs.All.end();)
			{
				if (it->second->Owner != owner)
				{
					++it;
					continue;
				}
				it->second->Stop->store(true);
				if (it->second->Unclaimed)
					unclaimed.push_back(std::move(it->second->Unclaimed));
				it = jobs.All.erase(it);
			}
		}
		for (JobUnclaimed& give : unclaimed)
			give();
	}

	bool JobStopping() { return t_JobStop && t_JobStop->load(std::memory_order_relaxed); }

	void OpenJobs(lua_State* L)
	{
		lua_newtable(L);
		lua_pushlightuserdata(L, &g_Marker);
		lua_setfield(L, -2, "marker");
		const luaL_Reg functions[] = { { "done", JobsDone }, { "pending", JobsPending }, { "wait", JobsWait }, { "forget", JobsForget },
			{ "completed", JobsCompleted },
			{ "register", JobsRegister }, { nullptr, nullptr } };
		for (const luaL_Reg* f = functions; f->name; f++)
		{
			lua_pushcfunction(L, f->func, f->name);
			lua_setfield(L, -2, f->name);
		}
	}

} // namespace cluau::runtime::detail
