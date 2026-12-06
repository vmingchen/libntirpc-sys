/* Exercise the actual TCP accept/error/teardown code without worker timing.
 * Only descriptor lookup, accept, event rearming, and work scheduling are
 * controlled. The constructors, callback installation, and destructors are real.
 */
#define accept teardown_accept
#define svc_xprt_lookup teardown_lookup
#define __rpc_fd2sockinfo teardown_sockinfo
#define __rpc_sockinfo2netid teardown_netid
#define svc_rqst_rearm_events_locked teardown_rearm
#define svc_rqst_xprt_unregister teardown_unregister
#define work_pool_submit teardown_submit
#include "../vendor/ntirpc/src/svc_vc.c"

static SVCXPRT *lookup_xprt;
static int accepted_fd;
static unsigned unlinked, unreferenced, freed, submitted, destroyed;
enum failure { NONE, SOCKINFO, NETID };
static enum failure failure;

int teardown_accept(int fd, struct sockaddr *addr, socklen_t *len)
{
	struct sockaddr_in peer = {.sin_family = AF_INET};
	assert(*len >= sizeof(peer));
	memcpy(addr, &peer, sizeof(peer));
	*len = sizeof(peer);
	return accepted_fd;
}

SVCXPRT *teardown_lookup(int fd, svc_xprt_setup_t setup)
{
	assert(lookup_xprt && lookup_xprt->xp_fd == fd);
	SVC_REF(lookup_xprt, SVC_REF_FLAG_NONE);
	rpc_dplx_rli(REC_XPRT(lookup_xprt));
	return lookup_xprt;
}

int teardown_sockinfo(int fd, struct __rpc_sockinfo *si)
{
	assert(fd == accepted_fd);
	memset(si, 0, sizeof(*si));
	si->si_af = AF_INET;
	si->si_socktype = SOCK_STREAM;
	si->si_proto = IPPROTO_TCP;
	return failure != SOCKINFO;
}

int teardown_netid(struct __rpc_sockinfo *si, const char **netid)
{
	*netid = "tcp";
	return failure != NETID;
}

int teardown_rearm(SVCXPRT *xprt, uint16_t flags)
{
	return 0;
}

void teardown_unregister(SVCXPRT *xprt, uint32_t flags)
{
	assert(xprt == lookup_xprt);
	assert(xprt->xp_ops && xprt->xp_ops->xp_destroy);
	++unlinked;
}

int teardown_submit(struct work_pool *pool, struct work_pool_entry *entry)
{
	assert(entry->fun == svc_vc_destroy_task);
	assert(lookup_xprt->xp_refcnt == 0);
	++submitted;
	entry->fun(entry);
	lookup_xprt = NULL;
	return 0;
}

static void unref_user_data(SVCXPRT *xprt)
{
	++unreferenced;
}

static enum xprt_stat free_user_data(SVCXPRT *xprt)
{
	++freed;
	return XPRT_DESTROYED;
}

static void count_destroy(SVCXPRT *xprt, u_int flags,
			  const char *tag, const int line)
{
	++destroyed;
}

static void check_guards(void)
{
	struct xp_ops no_callbacks = {0};
	for (int present = 0; present < 2; ++present) {
		SVCXPRT release = {
			.xp_ops = present ? &no_callbacks : NULL,
			.xp_refcnt = 1, .xp_flags = SVC_XPRT_FLAG_READY,
			.xp_fd = RPC_ANYFD, .xp_fd_send = RPC_ANYFD,
		};
		SVC_RELEASE(&release, SVC_RELEASE_FLAG_NONE);
		assert(release.xp_refcnt == 0);
		assert(release.xp_flags & SVC_XPRT_FLAG_RELEASING);
		SVCXPRT destroy = {
			.xp_ops = present ? &no_callbacks : NULL,
			.xp_refcnt = 1, .xp_flags = SVC_XPRT_FLAG_READY,
			.xp_fd = RPC_ANYFD, .xp_fd_send = RPC_ANYFD,
		};
		SVC_DESTROY(&destroy);
		assert(destroy.xp_refcnt == 0);
		assert(destroy.xp_flags & SVC_XPRT_FLAG_DESTROYED);
	}
}

static void check_failed_constructor(enum failure inject)
{
	failure = inject;
	accepted_fd = open("/dev/null", O_RDONLY);
	assert(accepted_fd >= 0);
	struct svc_vc_xprt *xd = svc_vc_xprt_zalloc();
	lookup_xprt = &xd->sx_dr.xprt;
	lookup_xprt->xp_fd = accepted_fd;
	lookup_xprt->xp_fd_send = RPC_ANYFD;
	lookup_xprt->xp_flags = SVC_XPRT_FLAG_INITIAL;
	struct __rpc_sockinfo si;
	assert(makefd_xprt(accepted_fd, 0, 0, &si, SVC_XPRT_FLAG_CLOSE) == NULL);
	assert(!(lookup_xprt->xp_flags & SVC_XPRT_FLAG_INITIALIZED));
	assert(lookup_xprt->xp_refcnt == 1); /* Failed call dropped its lookup ref. */
	assert(lookup_xprt->xp_ops == NULL);
	SVC_DESTROY(lookup_xprt);
	assert(lookup_xprt->xp_refcnt == 0);
	/* PR #427 guards partial transports but does not supply their missing
	 * subtype destructor or stale-table cleanup. This fixture owns its mock
	 * lookup allocation and frees it explicitly; do not claim a leak fix.
	 */
	svc_vc_xprt_free(xd);
	lookup_xprt = NULL;
	close(accepted_fd);
}

static void check_accept_teardown(void)
{
	failure = NONE;
	struct svc_vc_xprt *listener = svc_vc_xprt_zalloc();
	struct xp_ops listener_ops = {
		.xp_unref_user_data = unref_user_data,
		.xp_free_user_data = free_user_data,
	};
	listener->sx_dr.xprt.xp_ops = &listener_ops;
	accepted_fd = open("/dev/null", O_RDONLY);
	assert(accepted_fd >= 0);
	struct svc_vc_xprt *child = svc_vc_xprt_zalloc();
	lookup_xprt = &child->sx_dr.xprt;
	lookup_xprt->xp_fd = accepted_fd;
	lookup_xprt->xp_fd_send = RPC_ANYFD;
	/* A preexisting transport reaches the reject branch without INITIAL.
	 * Its missing ops must be installed before SVC_DESTROY/SVC_RELEASE.
	 */
	lookup_xprt->xp_flags = SVC_XPRT_FLAG_INITIALIZED;
	assert(svc_vc_rendezvous(&listener->sx_dr.xprt) == XPRT_DIED);
	assert(lookup_xprt == NULL);
	assert(unlinked == 1 && unreferenced == 1 && freed == 1 && submitted == 1);
	assert(fcntl(accepted_fd, F_GETFD) == -1 && errno == EBADF);
	svc_vc_xprt_free(listener);
}

static void check_valid_destroy(void)
{
	struct xp_ops ops = {.xp_destroy = count_destroy};
	SVCXPRT xprt = {
		.xp_ops = &ops, .xp_refcnt = 2, .xp_flags = SVC_XPRT_FLAG_READY,
		.xp_fd = RPC_ANYFD, .xp_fd_send = RPC_ANYFD,
	};
	SVC_DESTROY(&xprt);
	SVC_DESTROY(&xprt); /* Once-only destroy must not consume the caller ref. */
	assert(xprt.xp_refcnt == 1 && destroyed == 0);
	SVC_RELEASE(&xprt, SVC_RELEASE_FLAG_NONE);
	assert(xprt.xp_refcnt == 0 && destroyed == 1);
}

static void check_record_limit(void)
{
	int limit = __svc_maxrec;
	assert(limit == 4 * 1024 * 1024);

	struct svc_vc_xprt xd = {.sx_dr.maxrec = limit};
	assert(svc_vc_reserve_fragment(&xd, limit));
	assert(!svc_vc_reserve_fragment(&xd, 1));
	assert(xd.sx_record_bytes == (size_t)limit);

	xd.sx_record_bytes = 0;
	assert(!svc_vc_reserve_fragment(&xd, (size_t)limit + 1));
	assert(xd.sx_record_bytes == 0);
	assert(svc_vc_reserve_fragment(&xd, limit / 2));
	assert(!svc_vc_reserve_fragment(&xd, limit / 2 + 1));
	assert(svc_vc_reserve_fragment(&xd, limit / 2));
	assert(xd.sx_record_bytes == (size_t)limit);

	SVCXPRT *listener = &xd.sx_dr.xprt;
	int configured = 1024 * 1024;
	assert(svc_vc_rendezvous_control(listener, SVCSET_CONNMAXREC, &configured));
	for (int invalid = -1; invalid <= 0; ++invalid)
		assert(!svc_vc_rendezvous_control(listener, SVCSET_CONNMAXREC, &invalid));
	assert(svc_vc_rendezvous_control(listener, SVCGET_CONNMAXREC, &limit));
	assert(limit == configured);
}

int main(int argc, char **argv)
{
	if (argc == 1 || !strcmp(argv[1], "guards"))
		check_guards();
	if (argc == 1 || !strcmp(argv[1], "sockinfo"))
		check_failed_constructor(SOCKINFO);
	if (argc == 1 || !strcmp(argv[1], "netid"))
		check_failed_constructor(NETID);
	if (argc == 1 || !strcmp(argv[1], "accept"))
		check_accept_teardown();
	if (argc == 1 || !strcmp(argv[1], "valid"))
		check_valid_destroy();
	if (argc == 1 || !strcmp(argv[1], "record-limit"))
		check_record_limit();
	return 0;
}
