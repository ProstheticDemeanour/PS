import { create } from 'zustand';

interface JobIdentity {
	readonly id: string;
	readonly name: string;
}

/** only one call to the core*/
export type Job =
  | (JobIdentity & {
      readonly status: 'running';
      readonly fraction: number;
      readonly message: string;
    })
  | (JobIdentity & { readonly status: 'done' })
  | (JobIdentity & { readonly status: 'failed'; readonly errorText: string })
  | (JobIdentity & { readonly status: 'cancelled' });

export interface JobStoreState {
  /** Newest first. */
  readonly jobs: readonly Job[];
  readonly startJob: (jobId: string, name: string) => void;
  readonly updateProgress: (jobId: string, fraction: number, message: string) => void;
  readonly finishJob: (jobId: string) => void;
  readonly failJob: (jobId: string, errorText: string) => void;
  readonly cancelJob: (jobId: string) => void;
  readonly clearFinished: () => void;
}

/** Returns a new list in which the job with this id has been rewritten by `rewrite`. */
function rewriteJob(
  jobs: readonly Job[],
  jobId: string,
  rewrite: (job: Job) => Job,
): readonly Job[] {
  return jobs.map((job) => (job.id === jobId ? rewrite(job) : job));
}

/**
 * Ends a job, but only if it is still running. A late progress or result event for a job that has
 * already ended is ignored. `end` builds the final job from the id and name it already has.
 */
function endRunningJob(
  jobs: readonly Job[],
  jobId: string,
  end: (identity: JobIdentity) => Job,
): readonly Job[] {
  return rewriteJob(jobs, jobId, (job) =>
    job.status === 'running' ? end({ id: job.id, name: job.name }) : job,
  );
}

/**
 * The job store. Components read from it; only the named actions below change it, so the whole
 * life of a job is visible in one place.
 */
export const useJobStore = create<JobStoreState>()((set) => ({
  jobs: [],

  startJob: (jobId, name) => {
    const running: Job = { id: jobId, name, status: 'running', fraction: 0, message: '' };
    set((state) => ({ jobs: [running, ...state.jobs] }));
  },

  updateProgress: (jobId, fraction, message) => {
    set((state) => ({
      jobs: rewriteJob(state.jobs, jobId, (job) =>
        job.status === 'running' ? { ...job, fraction, message } : job,
      ),
    }));
  },

  finishJob: (jobId) => {
    set((state) => ({
      jobs: endRunningJob(state.jobs, jobId, (identity) => ({ ...identity, status: 'done' })),
    }));
  },

  failJob: (jobId, errorText) => {
    set((state) => ({
      jobs: endRunningJob(state.jobs, jobId, (identity) => ({
        ...identity,
        status: 'failed',
        errorText,
      })),
    }));
  },

  cancelJob: (jobId) => {
    set((state) => ({
      jobs: endRunningJob(state.jobs, jobId, (identity) => ({ ...identity, status: 'cancelled' })),
    }));
  },

  clearFinished: () => {
    set((state) => ({ jobs: state.jobs.filter((job) => job.status === 'running') }));
  },
}));