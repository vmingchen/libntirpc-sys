/* Drive the real UDP receive/reply paths with deterministic packet metadata. */
#define recvmsg udp_recvmsg
#define sendmsg udp_sendmsg
#define svc_rqst_rearm_events_locked udp_rearm
#include "../vendor/ntirpc/src/svc_dg.c"
#include <arpa/inet.h>
#include <assert.h>

enum packet { IPV4_UNICAST, IPV6_LINK_LOCAL, IPV6_GROUP, MAPPED_BROADCAST,
	      MAPPED_BROADCAST_V6_ONLY };
static enum packet packet;
static int receive_flags;
static unsigned replies;
static struct in_pktinfo v4 = {.ipi_ifindex = 3};
static struct in6_pktinfo v6 = {.ipi6_ifindex = 3};

int udp_rearm(SVCXPRT *xprt, uint16_t flags)
{
	return 0;
}

ssize_t udp_recvmsg(int fd, struct msghdr *msg, int flags)
{
	struct sockaddr *peer = msg->msg_name;
	struct cmsghdr *cmsg = CMSG_FIRSTHDR(msg);
	size_t used = 0;

	msg->msg_flags = receive_flags;
	if (packet == IPV4_UNICAST) {
		peer->sa_family = AF_INET;
		msg->msg_namelen = sizeof(struct sockaddr_in);
	} else {
		struct sockaddr_in6 *addr = msg->msg_name;
		addr->sin6_family = AF_INET6;
		msg->msg_namelen = sizeof(*addr);
		if (packet == MAPPED_BROADCAST || packet == MAPPED_BROADCAST_V6_ONLY)
			assert(inet_pton(AF_INET6, "::ffff:127.0.0.1",
					 &addr->sin6_addr) == 1);

		/* Linux can return IPV6_PKTINFO before IP_PKTINFO. */
		used += CMSG_SPACE(sizeof(v6));
		assert(cmsg && msg->msg_controllen >= used);
		cmsg->cmsg_level = IPPROTO_IPV6;
		cmsg->cmsg_type = IPV6_PKTINFO;
		cmsg->cmsg_len = CMSG_LEN(sizeof(v6));
		memcpy(CMSG_DATA(cmsg), &v6, sizeof(v6));
		cmsg = CMSG_NXTHDR(msg, cmsg);
	}
	if (packet == IPV4_UNICAST || packet == MAPPED_BROADCAST) {
		used += CMSG_SPACE(sizeof(v4));
		assert(cmsg && msg->msg_controllen >= used);
		cmsg->cmsg_level = IPPROTO_IP;
		cmsg->cmsg_type = IP_PKTINFO;
		cmsg->cmsg_len = CMSG_LEN(sizeof(v4));
		memcpy(CMSG_DATA(cmsg), &v4, sizeof(v4));
	}
	msg->msg_controllen = used;
	return 32;
}

ssize_t udp_sendmsg(int fd, const struct msghdr *msg, int flags)
{
	const struct cmsghdr *cmsg = CMSG_FIRSTHDR(msg);
	assert(msg->msg_namelen == (packet == IPV4_UNICAST
				    ? sizeof(struct sockaddr_in)
				    : sizeof(struct sockaddr_in6)));
	if (receive_flags & MSG_CTRUNC) {
		assert(cmsg == NULL && msg->msg_controllen == 0);
	} else if (packet == IPV4_UNICAST || packet == MAPPED_BROADCAST ||
		   packet == MAPPED_BROADCAST_V6_ONLY) {
		assert(cmsg && cmsg->cmsg_level == IPPROTO_IP);
		assert(cmsg->cmsg_type == IP_PKTINFO);
		assert(cmsg->cmsg_len == CMSG_LEN(sizeof(v4)));
		if (packet == MAPPED_BROADCAST_V6_ONLY) {
			struct in_pktinfo reply;
			memcpy(&reply, CMSG_DATA(cmsg), sizeof(reply));
			assert(reply.ipi_ifindex == v6.ipi6_ifindex);
			assert(reply.ipi_spec_dst.s_addr == htonl(INADDR_ANY));
		} else {
			assert(!memcmp(CMSG_DATA(cmsg), &v4, sizeof(v4)));
		}
	} else {
		assert(cmsg && cmsg->cmsg_level == IPPROTO_IPV6);
		assert(cmsg->cmsg_type == IPV6_PKTINFO);
		assert(cmsg->cmsg_len == CMSG_LEN(sizeof(v6)));
		struct in6_pktinfo reply;
		memcpy(&reply, CMSG_DATA(cmsg), sizeof(reply));
		assert(reply.ipi6_ifindex == v6.ipi6_ifindex);
		if (packet == IPV6_LINK_LOCAL)
			assert(IN6_ARE_ADDR_EQUAL(&reply.ipi6_addr, &v6.ipi6_addr));
		else
			assert(IN6_IS_ADDR_UNSPECIFIED(&reply.ipi6_addr));
	}
	++replies;
	return msg->msg_iov[0].iov_len;
}

static enum xprt_stat check_request(SVCXPRT *xprt)
{
	struct netbuf *local = svc_getlocal_netbuf(xprt);
	assert(local->buf == svc_getrpclocal(xprt));
	if (receive_flags & MSG_CTRUNC) {
		assert(local->len == 0);
	} else if (packet == IPV4_UNICAST || packet == MAPPED_BROADCAST) {
		const struct sockaddr_in *addr = local->buf;
		assert(local->len == sizeof(*addr) && addr->sin_family == AF_INET);
		assert(addr->sin_port == htons(2049));
		assert(addr->sin_addr.s_addr == v4.ipi_addr.s_addr);
	} else {
		const struct sockaddr_in6 *addr = local->buf;
		assert(local->len == sizeof(*addr) && addr->sin6_family == AF_INET6);
		assert(addr->sin6_port == htons(2049));
		assert(IN6_ARE_ADDR_EQUAL(&addr->sin6_addr, &v6.ipi6_addr));
		if (packet == IPV6_LINK_LOCAL)
			assert(addr->sin6_scope_id == v6.ipi6_ifindex);
	}
	struct svc_req req = {.rq_xprt = xprt};
	req.rq_msg.rm_direction = REPLY;
	req.rq_msg.rm_reply.rp_stat = MSG_ACCEPTED;
	req.rq_msg.rm_reply.rp_acpt.ar_stat = SUCCESS;
	assert(svc_dg_reply(&req) == XPRT_IDLE);
	SVC_RELEASE(xprt->xp_parent, SVC_RELEASE_FLAG_NONE);
	svc_dg_xprt_free(su_data(xprt));
	return XPRT_IDLE;
}

static void check_packet(enum packet kind)
{
	int af = kind == IPV4_UNICAST ? AF_INET : AF_INET6;
	struct svc_dg_xprt *su = svc_dg_xprt_zalloc(0);
	SVCXPRT *listener = &su->su_dr.xprt;
	su->su_dr.maxrec = 256;
	svc_dg_rendezvous_ops(listener);
	listener->xp_dispatch.rendezvous_cb = check_request;
	__rpc_address_setup(&listener->xp_local);
	packet = kind;
	if (af == AF_INET) {
		struct sockaddr_in *addr = listener->xp_local.nb.buf;
		addr->sin_family = af;
		addr->sin_port = htons(2049);
	} else {
		struct sockaddr_in6 *addr = listener->xp_local.nb.buf;
		addr->sin6_family = af;
		addr->sin6_port = htons(2049);
	}
	receive_flags = 0;
	assert(svc_dg_rendezvous(listener) == XPRT_IDLE);
	receive_flags = MSG_CTRUNC;
	assert(svc_dg_rendezvous(listener) == XPRT_IDLE);
	su->su_dr.maxrec = 0;
	svc_dg_xprt_free(su);
}

int main(void)
{
	v4.ipi_addr.s_addr = htonl(INADDR_LOOPBACK);
	v4.ipi_spec_dst = v4.ipi_addr;
	check_packet(IPV4_UNICAST);
	assert(inet_pton(AF_INET6, "fe80::1", &v6.ipi6_addr) == 1);
	check_packet(IPV6_LINK_LOCAL);
	assert(inet_pton(AF_INET6, "ff02::202", &v6.ipi6_addr) == 1);
	check_packet(IPV6_GROUP);

	/* The destination is a broadcast, but ipi_spec_dst is unicast. */
	v4.ipi_addr.s_addr = htonl(INADDR_BROADCAST);
	assert(inet_pton(AF_INET6, "::ffff:255.255.255.255", &v6.ipi6_addr) == 1);
	check_packet(MAPPED_BROADCAST);
	check_packet(MAPPED_BROADCAST_V6_ONLY);
	assert(replies == 10);
	return 0;
}
