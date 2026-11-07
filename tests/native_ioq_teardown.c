/* A write submitted to the work pool must be owned until that work either
 * runs to completion or is cancelled during transport teardown.
 *
 * Use the real write-submit and clear-requests implementations, but a work
 * pool with no worker threads.  That keeps the submitted entry queued so we
 * can verify teardown removes it before freeing the xdr_ioq.
 */
#include "config.h"
#include <assert.h>
#include <string.h>
#include <rpc/rpc.h>
#include "../vendor/ntirpc/src/rpc_dplx_internal.h"

static struct work_pool ioq_test_pool;
#define svc_work_pool ioq_test_pool
#include "../vendor/ntirpc/src/svc_ioq.c"
#include "../vendor/ntirpc/src/svc_rqst.c"

static void reset_pool(void)
{
	memset(&ioq_test_pool, 0, sizeof(ioq_test_pool));
	poolq_head_setup(&ioq_test_pool.pqh);
	TAILQ_INIT(&ioq_test_pool.wptqh);
	ioq_test_pool.params.thrd_min = 1;
	ioq_test_pool.params.thrd_max = 1;
}

static struct xdr_ioq *new_ioq(struct rpc_dplx_rec *rec)
{
	struct xdr_ioq *xioq =
		xdr_ioq_create(RPC_MAXDATA_DEFAULT,
			       RPC_MAXDATA_DEFAULT * 2, UIO_FLAG_FREE);

	xioq->xdrs[0].x_lib[1] = &rec->xprt;
	return xioq;
}

static void check_submit_owns_entry(void)
{
	struct rpc_dplx_rec rec;
	struct xdr_ioq *xioq;

	reset_pool();
	rpc_dplx_rec_init(&rec);
	rec.xprt.xp_flags = SVC_XPRT_FLAG_READY;
	rec.xprt.xp_fd = RPC_ANYFD;
	rec.xprt.xp_fd_send = RPC_ANYFD;
	xioq = new_ioq(&rec);

	svc_ioq_write_submit(&rec.xprt, xioq);

	/* The queued work item still owns this buffer.  clear_requests() must
	 * not be able to free it until the callback runs or is cancelled.
	 */
	assert(xioq->ioq_s.qflags & IOQ_FLAG_WORKING);
	assert(!TAILQ_EMPTY(&rec.writeq.qh));
	assert(!TAILQ_EMPTY(&ioq_test_pool.pqh.qh));

	/* A starved pool cannot run the callback.  Teardown has to cancel the
	 * queued entry, then free the buffer itself.
	 */
	clear_requests(&rec);
	assert(TAILQ_EMPTY(&ioq_test_pool.pqh.qh));
	assert(TAILQ_EMPTY(&rec.writeq.qh));
	assert(rec.xprt.xp_refcnt == 1);

	poolq_head_destroy(&ioq_test_pool.pqh);
	rpc_dplx_rec_destroy(&rec);
}

static void check_active_writer_does_not_double_submit(void)
{
	struct rpc_dplx_rec rec;
	struct xdr_ioq *xioq;

	reset_pool();
	rpc_dplx_rec_init(&rec);
	rec.xprt.xp_flags = SVC_XPRT_FLAG_READY | SVC_XPRT_FLAG_IOQ_WRITING;
	rec.xprt.xp_fd = RPC_ANYFD;
	rec.xprt.xp_fd_send = RPC_ANYFD;
	xioq = new_ioq(&rec);

	svc_ioq_write_submit(&rec.xprt, xioq);

	/* The active writer will drain this entry from writeq.  Submitting a
	 * second work item for it would let both of them free the same buffer.
	 */
	assert(!(xioq->ioq_s.qflags & IOQ_FLAG_WORKING));
	assert(!TAILQ_EMPTY(&rec.writeq.qh));
	assert(TAILQ_EMPTY(&ioq_test_pool.pqh.qh));

	rec.xprt.xp_flags &= ~SVC_XPRT_FLAG_IOQ_WRITING;
	clear_requests(&rec);
	assert(TAILQ_EMPTY(&rec.writeq.qh));
	assert(rec.xprt.xp_refcnt == 1);

	poolq_head_destroy(&ioq_test_pool.pqh);
	rpc_dplx_rec_destroy(&rec);
}

static void check_cancelled_send_event_releases_reference(void)
{
	struct rpc_dplx_rec rec;
	struct xdr_ioq *xioq;

	reset_pool();
	rpc_dplx_rec_init(&rec);
	rec.xprt.xp_flags = SVC_XPRT_FLAG_READY;
	rec.xprt.xp_fd = RPC_ANYFD;
	rec.xprt.xp_fd_send = RPC_ANYFD;
	xioq = new_ioq(&rec);

	/* Model the state published by svc_rqst_epoll_event() after a blocked
	 * output request becomes writable: the queue entry owns one reference,
	 * and the pending send callback owns the event lookup reference.
	 */
	assert(add_ioq_to_write_queue(&rec.xprt, xioq, false));
	SVC_REF(&rec.xprt, SVC_REF_FLAG_NONE);
	xioq->rec = &rec;
	xioq->ioq_wpe.fun = svc_rqst_xprt_task_send;
	atomic_set_uint16_t_bits(&xioq->ioq_s.qflags, IOQ_FLAG_WORKING);
	assert(work_pool_submit(&ioq_test_pool, &xioq->ioq_wpe) == 0);
	assert(rec.xprt.xp_refcnt == 3);

	clear_requests(&rec);
	assert(TAILQ_EMPTY(&ioq_test_pool.pqh.qh));
	assert(TAILQ_EMPTY(&rec.writeq.qh));
	assert(rec.xprt.xp_refcnt == 1);

	poolq_head_destroy(&ioq_test_pool.pqh);
	rpc_dplx_rec_destroy(&rec);
}

int main(void)
{
	check_submit_owns_entry();
	check_active_writer_does_not_double_submit();
	check_cancelled_send_event_releases_reference();
	return 0;
}
