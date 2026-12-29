/*
 * Apple Events between processes.  An event is one Mach message with macOS's layout (measured on macOS 26.7.2 by
 * receiving what Apple's framework sends): a fixed block with the class, the id, the timeout and the send mode, padding,
 * and right-aligned at the end a serialization that is read backwards, followed by its length.  The sender finds the
 * receiver's port with appleeventsd (command 300); a receiver announces its port with command 100 (AEGetRegisteredMachPort).
 *
 * A value in the serialization, in memory order:
 * Data of 16384 bytes or more is not in the serialization but in an out-of-line descriptor; the descriptors are in the
 * order the reader meets their values, before the reply port's.
 *
 *   null      type, 1
 *   scalar    data, length, type, 2
 *   list      the items from the last to the first, count, type, 3
 *   record    the same with each value followed by its keyword, count, type, 4
 *   event     class, id, 0x0fff:16, return id:16, transaction, timeout, interaction, reply wanted, 0, 1, sender's pid,
 *             0, 0, 0, 'i386', the attributes (0, or a record value and ';;;;'), the parameters as for a record,
 *             count, 'aevt', 5, type, 5
 */

enum {
	MACH_MIN = 4044,		/* what Apple's sends at least */
	MACH_MAX = 64 << 20,
	FIXED = 0x48,			/* after the descriptors: the serialization never starts before this */
	OUT_OF_LINE = 16384,
	OOL_MAX = 256,
	errAETimeout = -1712,
	connectionInvalid = -609,
};

/* the message is in the machine's byte order */
static void word(struct buf *b, uint32_t v)
{
	put(b, &v, 4);
}

static void put16(struct buf *b, uint16_t v)
{
	put(b, &v, 2);
}

/* the values that do not go into the serialization, in the order it is written */
struct ool {
	const struct store *s[OOL_MAX];
	unsigned n;
};

static void encode(struct buf *b, struct ool *ool, DescType type, const struct store *s, int outer);

static void encode_entries(struct buf *b, struct ool *ool, const struct store *s, int keyed)
{
	for (long i = s ? s->count : 0; i-- > 0;) {
		encode(b, ool, s->items[i].type, s->items[i].store, 0);
		if (keyed)
			word(b, s->items[i].key);
	}
	word(b, s ? (uint32_t)s->count : 0);
}

/* the attributes the fixed block of a serialized event carries; the others travel in the attribute record */
static int fixed_attribute(AEKeyword k)
{
	switch (k) {
	case 'tran': case 'addr': case 'tbsc': case 'inte': case 'repq': case 'remo': case 'from': case 'frec':
		return 1;
	}
	return 0;
}

static uint32_t attribute_value(const struct store *s, AEKeyword key)
{
	uint32_t v = 0;
	long i = key_index(s->attrs, key);
	const struct store *a = i < 0 ? NULL : s->attrs->items[i].store;
	if (a && a->size >= 4)
		memcpy(&v, a->data, 4);
	return v;
}

static void encode_event(struct buf *b, struct ool *ool, const struct store *s)
{
	word(b, s->evclass);
	word(b, s->evid);
	put16(b, 0x0fff);
	put16(b, (uint16_t)s->rtid);
	word(b, attribute_value(s, 'tran'));
	word(b, s->timo);
	word(b, attribute_value(s, 'inte'));
	word(b, attribute_value(s, 'repq'));
	word(b, 0);
	word(b, 1);
	word(b, (uint32_t)getpid());
	word(b, 0);
	word(b, 0);
	word(b, 0);
	word(b, 'i386');
	long n = 0;
	for (long i = s->attrs->count; i-- > 0;) {
		const struct item *it = &s->attrs->items[i];
		if (fixed_attribute(it->key))
			continue;
		encode(b, ool, it->type, it->store, 0);
		word(b, it->key);
		n++;
	}
	if (n) {
		word(b, (uint32_t)n);
		word(b, typeAERecord);
		word(b, 4);
		word(b, ';;;;');
	} else {
		word(b, 0);
	}
	encode_entries(b, ool, s, 1);
}

static void encode(struct buf *b, struct ool *ool, DescType type, const struct store *s, int outer)
{
	if (s && s->shape == EVENT) {
		if (outer)
			word(b, 0);
		encode_event(b, ool, s);
		word(b, type);
		word(b, 5);
		word(b, type);
		word(b, 5);
		return;
	}
	if (s && s->shape != SCALAR) {
		encode_entries(b, ool, s, s->shape == RECORD);
		word(b, type);
		word(b, s->shape == RECORD ? 4 : 3);
		return;
	}
	if (type == typeNull) {
		word(b, type);
		word(b, 1);
		return;
	}
	if (s && s->size >= OUT_OF_LINE) {
		if (ool->n < OOL_MAX)
			ool->s[ool->n++] = s;
		else
			b->failed = 1;
	} else if (s) {
		put(b, s->data, s->size);
	}
	word(b, s ? (uint32_t)s->size : 0);
	word(b, type);
	word(b, 2);
}

/* ---- reading backwards ---------------------------------------------------------------------------------------------- */

struct back {
	const unsigned char *p;
	size_t left;
	int bad;
	const unsigned char *descriptors;	/* the next one; "ports" of them are left */
	uint32_t ports;
};

/* the next out-of-line region of the message; port descriptors are passed over */
static const unsigned char *take_ool(struct back *b, size_t n)
{
	while (b->ports) {
		const unsigned char *d = b->descriptors;
		b->ports--;
		if (d[11] == MACH_MSG_PORT_DESCRIPTOR) {
			b->descriptors += sizeof(mach_msg_port_descriptor_t);
			continue;
		}
		mach_msg_ool_descriptor_t o;
		memcpy(&o, d, sizeof o);
		b->descriptors += sizeof o;
		if (o.size == n)
			return o.address;
		break;
	}
	b->bad = 1;
	return NULL;
}

static const unsigned char *take(struct back *b, size_t n)
{
	if (b->bad || n > b->left) {
		b->bad = 1;
		return NULL;
	}
	b->left -= n;
	return b->p + b->left;
}

static uint32_t take32(struct back *b)
{
	uint32_t v = 0;
	const unsigned char *p = take(b, 4);
	if (p)
		memcpy(&v, p, 4);
	return v;
}

static int decode(struct back *b, DescType *type, struct store **out, int depth);

/* count entries; they come in their order when read backwards */
static int decode_entries(struct back *b, struct store *s, int keyed, int depth)
{
	uint32_t count = take32(b);
	for (uint32_t i = 0; i < count && !b->bad; i++) {
		AEKeyword key = keyed ? take32(b) : 0;
		DescType type;
		struct store *v;
		if (decode(b, &type, &v, depth + 1) || item_set(s, -1, key, type, v))
			return -1;
	}
	return b->bad ? -1 : 0;
}

static int set_fixed(struct store *s, AEKeyword key, DescType type, uint32_t a, uint32_t c, size_t n)
{
	uint32_t v[2] = { a, c };
	return set_attribute(s, key, type, v, n) ? -1 : 0;
}

static struct store *decode_event(struct back *b, int depth)
{
	struct store *s = store_new(EVENT, NULL, 0), *attrs = NULL;
	if (!s || !(s->attrs = store_new(RECORD, NULL, 0)))
		goto bad;
	if (decode_entries(b, s, 1, depth))
		goto bad;
	uint32_t mark = take32(b);
	if (mark == ';;;;') {
		DescType type;
		if (decode(b, &type, &attrs, depth + 1) || !attrs || attrs->shape != RECORD)
			goto bad;
	} else if (mark) {
		goto bad;
	}
	if (take32(b) != 'i386')
		goto bad;
	take(b, 12);
	uint32_t pid = take32(b);
	take(b, 8);
	uint32_t repq = take32(b), interaction = take32(b);
	s->timo = take32(b);
	uint32_t transaction = take32(b), ids = take32(b);
	s->evid = take32(b);
	s->evclass = take32(b);
	if (b->bad)
		goto bad;
	s->rtid = (int16_t)(ids >> 16);
	/* the application's attributes first, then the fixed ones, as AECreateAppleEvent makes them */
	for (long i = 0; attrs && i < attrs->count; i++) {
		struct item *it = &attrs->items[i];
		if (item_set(s->attrs, -1, it->key, it->type, it->store))
			goto bad;
		it->store = NULL;
	}
	if (set_fixed(s, 'tran', 'long', transaction, 0, 4) || set_fixed(s, 'addr', 'psn ', 1, pid, 8) ||
	    set_fixed(s, 'tbsc', 'psn ', 0, 0, 8) || set_fixed(s, 'inte', 'long', interaction, 0, 4) ||
	    set_fixed(s, 'repq', 'long', repq, 0, 4) || set_fixed(s, 'remo', 'long', 0, 0, 4) ||
	    set_fixed(s, 'from', 'psn ', 1, pid, 8) || set_fixed(s, 'frec', 'long', 0, 0, 4))
		goto bad;
	store_free(attrs);
	return s;
bad:
	store_free(attrs);
	store_free(s);
	return NULL;
}

/* -1 when the bytes are not a value; *out may stay NULL (no data) */
static int decode(struct back *b, DescType *type, struct store **out, int depth)
{
	*out = NULL;
	if (depth > 64)
		return -1;
	uint32_t tag = take32(b);
	*type = take32(b);
	if (b->bad)
		return -1;
	switch (tag) {
	case 1:
		return 0;
	case 2: {
		uint32_t n = take32(b);
		const unsigned char *p = n >= OUT_OF_LINE ? take_ool(b, n) : take(b, n);
		if (!p)
			return -1;
		if (n || *type != typeNull)
			*out = store_new(SCALAR, p, n);
		return *out ? 0 : -1;
	}
	case 3:
	case 4:
		*out = store_new(tag == 3 ? LIST : RECORD, NULL, 0);
		if (!*out || decode_entries(b, *out, tag == 4, depth)) {
			store_free(*out);
			*out = NULL;
			return -1;
		}
		return 0;
	case 5:
		take32(b);	/* the type and 5 once more */
		take32(b);
		*out = decode_event(b, depth);
		return *out ? 0 : -1;
	}
	return -1;
}

/* ---- messages ------------------------------------------------------------------------------------------------------- */

/* Sends the event.  A request carries the port for the reply; a reply is sent to that port. */
static OSStatus send_message(const struct store *s, mach_port_t to, mach_msg_type_name_t disposition, mach_port_t reply_port,
    int is_reply, AESendMode mode)
{
	struct buf tail = { 0 };
	struct ool *ool = calloc(1, sizeof *ool);
	if (!ool)
		return memFullErr;
	encode(&tail, ool, 'aevt', s, 1);
	word(&tail, (uint32_t)tail.len);
	unsigned descriptors = ool->n + (is_reply ? 0 : 1);
	size_t base = descriptors ? 0x1c + ool->n * sizeof(mach_msg_ool_descriptor_t) +
	    (is_reply ? 0 : sizeof(mach_msg_port_descriptor_t)) : 0x18;
	size_t fixed = base + FIXED;
	size_t size = fixed + tail.len <= MACH_MIN ? MACH_MIN : (fixed + tail.len + 4095) & ~(size_t)4095;
	unsigned char *m = tail.failed || size > MACH_MAX ? NULL : calloc(1, size);
	if (!m) {
		free(tail.p);
		free(ool);
		return memFullErr;
	}
	mach_msg_header_t *h = (void *)m;
	h->msgh_bits = MACH_MSGH_BITS(disposition, 0) | (descriptors ? MACH_MSGH_BITS_COMPLEX : 0);
	h->msgh_size = (mach_msg_size_t)size;
	h->msgh_remote_port = to;
	h->msgh_id = is_reply;
	uint32_t *w = (uint32_t *)m;
	if (descriptors) {
		w[6] = descriptors;
		unsigned char *at = m + 0x1c;
		for (unsigned i = ool->n; i-- > 0;) {
			mach_msg_ool_descriptor_t d = { 0 };
			d.address = ool->s[i]->data;
			d.size = (mach_msg_size_t)ool->s[i]->size;
			d.copy = MACH_MSG_VIRTUAL_COPY;
			d.type = MACH_MSG_OOL_DESCRIPTOR;
			memcpy(at, &d, sizeof d);
			at += sizeof d;
		}
		if (!is_reply) {
			mach_msg_port_descriptor_t d = { 0 };
			d.name = reply_port;
			d.disposition = MACH_MSG_TYPE_MAKE_SEND;
			d.type = MACH_MSG_PORT_DESCRIPTOR;
			memcpy(at, &d, sizeof d);
		}
	}
	w += base / 4;
	w[0] = 3;
	w[4] = s->evclass;
	w[5] = s->evid;
	w[14] = is_reply ? 7200 : s->timo;
	w[16] = (uint32_t)mode;
	memcpy(m + size - tail.len, tail.p, tail.len);
	free(tail.p);
	free(ool);
	kern_return_t r = mach_msg(h, MACH_SEND_MSG | MACH_SEND_TIMEOUT, (mach_msg_size_t)size, 0, MACH_PORT_NULL, 10000,
	    MACH_PORT_NULL);
	free(m);
	return r == KERN_SUCCESS ? noErr : r == MACH_SEND_TIMED_OUT ? errAETimeout : connectionInvalid;
}

/* The event of a received message and, for a request, the port its reply goes to. */
static OSStatus read_message(const mach_msg_header_t *h, struct store **out, mach_port_t *reply_port, AESendMode *mode)
{
	const unsigned char *m = (const void *)h;
	const uint32_t *w = (const void *)h;
	size_t size = h->msgh_size;
	*out = NULL;
	if (reply_port)
		*reply_port = MACH_PORT_NULL;
	if (size < 0x18 + FIXED || size > MACH_MAX)
		return errAEEventNotHandled;
	/* the descriptors; the reply port is the last port among them */
	uint32_t count = h->msgh_bits & MACH_MSGH_BITS_COMPLEX ? w[6] : 0;
	size_t base = h->msgh_bits & MACH_MSGH_BITS_COMPLEX ? 0x1c : 0x18;
	mach_port_t back = MACH_PORT_NULL;
	for (uint32_t i = 0; i < count; i++) {
		if (base + sizeof(mach_msg_ool_descriptor_t) > size)
			return errAEEventNotHandled;
		if (m[base + 11] == MACH_MSG_PORT_DESCRIPTOR) {
			memcpy(&back, m + base, sizeof back);
			base += sizeof(mach_msg_port_descriptor_t);
		} else {
			base += sizeof(mach_msg_ool_descriptor_t);
		}
	}
	if (base + FIXED + 4 > size)
		return errAEEventNotHandled;
	uint32_t n;
	memcpy(&n, m + size - 4, 4);
	if (n > size - base - FIXED - 4)
		return errAEEventNotHandled;
	struct back b = { m + size - 4 - n, n, 0, m + 0x1c, count };
	DescType type;
	struct store *s;
	if (decode(&b, &type, &s, 0) || !s || s->shape != EVENT) {
		store_free(s);
		return errAEEventNotHandled;
	}
	if (reply_port)
		*reply_port = back;
	if (mode)
		*mode = (AESendMode)w[base / 4 + 16];
	*out = s;
	return noErr;
}

/* ---- appleeventsd --------------------------------------------------------------------------------------------------- */

static xpc_object_t daemon_call(xpc_object_t request)
{
	static xpc_connection_t c;
	pthread_mutex_lock(&handlers_lock);
	if (!c && (c = xpc_connection_create_mach_service("com.apple.coreservices.appleevents", NULL,
	    XPC_CONNECTION_MACH_SERVICE_PRIVILEGED))) {
		xpc_connection_set_event_handler(c, ^(xpc_object_t e) { (void)e; });
		xpc_connection_resume(c);
	}
	pthread_mutex_unlock(&handlers_lock);
	xpc_object_t r = c ? xpc_connection_send_message_with_reply_sync(c, request) : NULL;
	xpc_release(request);
	return r;
}

/* The port of the application the address names: a send right the caller releases. */
static OSStatus find_port(DescType type, const struct store *v, mach_port_t *port)
{
	*port = MACH_PORT_NULL;
	if (type == 'port' && v && v->size == 4) {
		memcpy(port, v->data, 4);
		return mach_port_mod_refs(mach_task_self(), *port, MACH_PORT_RIGHT_SEND, 1) ? procNotFound : noErr;
	}
	xpc_object_t q = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_int64(q, "command", 300);
	if (type == 'kpid' && v && v->size == 4) {
		int32_t pid;
		memcpy(&pid, v->data, 4);
		xpc_dictionary_set_int64(q, "pid", pid);
	} else if (type == 'psn ' && v && v->size == 8) {
		uint32_t psn[2];
		memcpy(psn, v->data, 8);
		xpc_dictionary_set_uint64(q, "asn", (uint64_t)psn[0] << 32 | psn[1]);
	} else if (type == 'bund' && v) {
		char *name = strndup((const char *)v->data, v->size);
		xpc_dictionary_set_string(q, "bundleID", name ? name : "");
		free(name);
	} else if (type == 'sign' && v && v->size == 4) {
		uint32_t sign;
		memcpy(&sign, v->data, 4);
		xpc_dictionary_set_uint64(q, "signature", sign);
	} else {
		xpc_release(q);
		return procNotFound;
	}
	xpc_object_t r = daemon_call(q);
	if (r && xpc_get_type(r) == XPC_TYPE_DICTIONARY) {
		xpc_object_t list = xpc_dictionary_get_value(r, "result");
		if (list && xpc_get_type(list) == XPC_TYPE_ARRAY && xpc_array_get_count(list))
			*port = xpc_dictionary_copy_mach_send(xpc_array_get_value(list, 0), "port");
	}
	if (r)
		xpc_release(r);
	return *port != MACH_PORT_NULL ? noErr : procNotFound;
}

static mach_port_t registered;

/* The process's Apple Event port: made and announced to appleeventsd on the first call. */
AE_EXPORT mach_port_t AEGetRegisteredMachPort(void)
{
	static pthread_mutex_t once = PTHREAD_MUTEX_INITIALIZER;
	pthread_mutex_lock(&once);
	mach_port_t p = registered;
	if (!p && !mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p)) {
		mach_port_insert_right(mach_task_self(), p, p, MACH_MSG_TYPE_MAKE_SEND);
		xpc_object_t q = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_int64(q, "command", 100);
		xpc_dictionary_set_string(q, "appName", getprogname());
		xpc_dictionary_set_int64(q, "signature", (int64_t)0x3f3f3f3f);
		xpc_dictionary_set_bool(q, "needsProcessAssertions", false);
		xpc_dictionary_set_mach_send(q, "port", p);
		xpc_object_t r = daemon_call(q);
		if (r)
			xpc_release(r);
		registered = p;
	}
	pthread_mutex_unlock(&once);
	return p;
}

static void release_ool(const mach_msg_header_t *h);

/* a message that was received while a reply was awaited and is not it: back into the queue it came from */
struct held {
	struct held *next;
	mach_msg_header_t *m;
};

static void requeue(struct held *h, mach_port_t port)
{
	while (h) {
		struct held *next = h->next;
		mach_msg_header_t *m = h->m;
		mach_msg_bits_t complex = m->msgh_bits & MACH_MSGH_BITS_COMPLEX;
		/* a right that came with the message to answer on goes back with it */
		mach_port_t answer = m->msgh_remote_port;
		m->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, answer ? MACH_MSGH_BITS_REMOTE(m->msgh_bits) : 0) | complex;
		m->msgh_remote_port = port;
		m->msgh_local_port = answer;
		if (mach_msg(m, MACH_SEND_MSG | MACH_SEND_TIMEOUT, m->msgh_size, 0, MACH_PORT_NULL, 100, MACH_PORT_NULL))
			mach_msg_destroy(m);
		free(m);
		free(h);
		h = next;
	}
}

static OSStatus wait_reply(mach_port_t port, int16_t rtid, AppleEvent *reply, long timeOutInTicks)
{
	struct held *held = NULL, **last = &held;
	int forever = timeOutInTicks == -2;	/* kNoTimeOut */
	uint64_t ms = (uint64_t)(timeOutInTicks < 0 ? 7200 : timeOutInTicks) * 50 / 3;
	uint64_t end = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + ms * 1000000;
	OSStatus err = noErr;
	for (;;) {
		uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
		mach_msg_timeout_t left = now < end ? (mach_msg_timeout_t)((end - now) / 1000000) : 0;
		mach_msg_option_t option = MACH_RCV_MSG | MACH_RCV_LARGE | (forever ? 0 : MACH_RCV_TIMEOUT);
		size_t size = 1 << 16;
		mach_msg_header_t *m = malloc(size);
		kern_return_t r = m ? mach_msg(m, option, 0, (mach_msg_size_t)size, port, left, MACH_PORT_NULL) : KERN_NO_SPACE;
		if (r == MACH_RCV_TOO_LARGE) {
			size = m->msgh_size + 128;
			free(m);
			m = size <= MACH_MAX ? malloc(size) : NULL;
			r = m ? mach_msg(m, option, 0, (mach_msg_size_t)size, port, left, MACH_PORT_NULL) : KERN_NO_SPACE;
		}
		if (r != KERN_SUCCESS) {
			free(m);
			err = r == MACH_RCV_TIMED_OUT ? errAETimeout : connectionInvalid;
			break;
		}
		struct store *answer = NULL;
		if (m->msgh_id == 1 && !read_message(m, &answer, NULL, NULL) && answer->rtid == rtid) {
			release_ool(m);
			free(m);
			if (reply)
				set_desc(reply, 'aevt', answer);
			else
				store_free(answer);
			break;
		}
		store_free(answer);
		struct held *h = malloc(sizeof *h);
		if (!h) {
			mach_msg_destroy(m);
			free(m);
			continue;
		}
		*h = (struct held){ NULL, m };
		*last = h;
		last = &h->next;
	}
	requeue(held, port);
	return err;
}

/* Sends to another process and, with kAEWaitReply, reads its answer. */
static OSStatus send_remote(struct store *s, DescType type, const struct store *address, AppleEvent *reply, AESendMode mode,
    long timeOutInTicks)
{
	mach_port_t to, back = MACH_PORT_NULL;
	/* a receiver asks the daemon about its sender: announce ourselves first, as Apple's does */
	if (type != 'port')
		AEGetRegisteredMachPort();
	OSStatus err = find_port(type, address, &to);
	if (err)
		return err;
	/* the reply comes to the registered port: ours answers the port of the request, Apple's the one the daemon knows */
	int wait = (mode & kAEWaitReply) == kAEWaitReply;
	back = AEGetRegisteredMachPort();
	if (!back)
		err = memFullErr;
	if (!err)
		err = send_message(s, to, MACH_MSG_TYPE_COPY_SEND, back, 0, mode);
	mach_port_deallocate(mach_task_self(), to);
	if (!err && wait)
		err = wait_reply(back, s->rtid, reply, timeOutInTicks);
	return err;
}

/* the 'ansr' event for a request that has arrived, addressed to its sender */
static OSStatus make_answer(const struct store *s, AppleEvent *reply)
{
	long i = key_index(s->attrs, 'addr');
	AEDesc address = { typeNull, NULL };
	if (i >= 0)
		address = (AEDesc){ s->attrs->items[i].type, (AEDataStorage)s->attrs->items[i].store };
	return AECreateAppleEvent('aevt', 'ansr', &address, s->rtid, (int32_t)attribute_value(s, 'tran'), reply);
}

AE_EXPORT OSStatus AEDecodeMessage(mach_msg_header_t *header, AppleEvent *theEvent, AppleEvent *reply)
{
	if (!header || !theEvent)
		return paramErr;
	set_null(theEvent);
	if (reply)
		set_null(reply);
	struct store *s;
	OSStatus err = read_message(header, &s, NULL, NULL);
	if (err)
		return err;
	set_desc(theEvent, 'aevt', s);
	return reply ? make_answer(s, reply) : noErr;
}

/* gives back the memory that came out of line */
static void release_ool(const mach_msg_header_t *h)
{
	const unsigned char *m = (const void *)h;
	uint32_t count = h->msgh_bits & MACH_MSGH_BITS_COMPLEX ? ((const uint32_t *)m)[6] : 0;
	size_t at = 0x1c;
	for (uint32_t i = 0; i < count && at + sizeof(mach_msg_ool_descriptor_t) <= h->msgh_size; i++) {
		if (m[at + 11] == MACH_MSG_PORT_DESCRIPTOR) {
			at += sizeof(mach_msg_port_descriptor_t);
			continue;
		}
		mach_msg_ool_descriptor_t d;
		memcpy(&d, m + at, sizeof d);
		vm_deallocate(mach_task_self(), (vm_address_t)d.address, d.size);
		at += sizeof d;
	}
}

/*
 * Event security: an event from a message reaches its handler only if a security handler lets it through (measured on
 * macOS 26.7.2).  Every handler whose class and id match, wildcards included, is asked: the (*,*) ones first, then
 * (*,id), (class,*) and (class,id), each group in the order of installation.  One that answers non-zero refuses, and so
 * does there being none (a command line tool that installs no handler takes no events): errAEPrivilegeError.
 */
struct security {
	struct security *next;
	AEEventClass evclass;
	AEEventID evid;
	AEEventHandlerUPP proc;
	SRefCon refcon;
};
static struct security *securities;
enum { errAEPrivilegeError = -10004, SECURITY_MAX = 128 };

AE_EXPORT OSErr _AEInstallEventSecurityHandler(AEEventClass theClass, AEEventID theID, AEEventHandlerUPP handler,
    SRefCon refcon)
{
	struct security *s = handler ? calloc(1, sizeof *s) : NULL;
	if (!s)
		return handler ? memFullErr : paramErr;
	*s = (struct security){ NULL, theClass, theID, handler, refcon };
	pthread_mutex_lock(&handlers_lock);
	struct security **at = &securities;
	while (*at)
		at = &(*at)->next;
	*at = s;
	pthread_mutex_unlock(&handlers_lock);
	return noErr;
}

static OSErr security_block(const AppleEvent *e, AppleEvent *reply, SRefCon refcon)
{
	return ((OSErr (^)(const AppleEvent *, AppleEvent *))refcon)(e, reply);
}

AE_EXPORT OSErr _AEInstallEventSecurityHandlerBlock(AEEventClass theClass, AEEventID theID, void *unused, void *block)
{
	(void)unused;
	if (!block)
		return paramErr;
	return _AEInstallEventSecurityHandler(theClass, theID, (AEEventHandlerUPP)security_block, _Block_copy(block));
}

static int event_allowed(const struct store *s, const AppleEvent *e, AppleEvent *reply)
{
	const AEEventClass classes[4] = { typeWildCard, typeWildCard, s->evclass, s->evclass };
	const AEEventID ids[4] = { typeWildCard, s->evid, typeWildCard, s->evid };
	struct security ask[SECURITY_MAX];
	int n = 0;
	pthread_mutex_lock(&handlers_lock);
	for (int k = 0; k < 4; k++) {
		if ((k == 1 && s->evid == typeWildCard) || (k == 2 && s->evclass == typeWildCard))
			continue;
		for (struct security *h = securities; h && n < SECURITY_MAX; h = h->next)
			if (h->evclass == classes[k] && h->evid == ids[k])
				ask[n++] = *h;
	}
	pthread_mutex_unlock(&handlers_lock);
	for (int i = 0; i < n; i++)
		if (((AEEventHandlerProcPtr)ask[i].proc)(e, reply, ask[i].refcon))
			return 0;
	return n > 0;
}

/* Hands the event of a message to its handler and sends the reply if the sender asked for one. */
AE_EXPORT OSStatus AEProcessMessage(mach_msg_header_t *header)
{
	if (!header)
		return paramErr;
	struct store *s;
	mach_port_t back;
	AESendMode mode;
	OSStatus err = read_message(header, &s, &back, &mode);
	if (err)
		return err;
	release_ool(header);	/* copied */
	AppleEvent ev, answer = { typeNull, NULL };
	set_desc(&ev, 'aevt', s);
	/* a reply that was queued (message id 1) goes to the handler of 'aevt' 'ansr' and is not answered */
	int wanted = header->msgh_id == 0 && back != MACH_PORT_NULL && (mode & 2);
	if (wanted)
		err = make_answer(s, &answer);
	struct event_handler h;
	OSStatus result = errAEEventNotHandled;
	if (!err && header->msgh_id == 0 && !event_allowed(s, &ev, &answer))
		result = errAEPrivilegeError;
	else if (!err && lookup_event_handler(s->evclass, s->evid, &h))
		result = ((AEEventHandlerProcPtr)h.proc)(&ev, &answer, h.refcon);
	if (!err && wanted) {
		if (result && event(&answer) && key_index(event(&answer), 'errn') < 0) {
			int32_t number = (int32_t)result;
			AEPutParamPtr(&answer, 'errn', 'long', &number, 4);
		}
		err = send_message(event(&answer), back, MACH_MSG_TYPE_COPY_SEND, MACH_PORT_NULL, 1, 0);
	}
	else if (!err && result == errAEPrivilegeError)
		err = result;
	if (back != MACH_PORT_NULL)
		mach_port_deallocate(mach_task_self(), back);
	AEDisposeDesc(&answer);
	AEDisposeDesc(&ev);
	return err;
}

#if __has_include(<CoreFoundation/CFMachPort.h>)
#include <CoreFoundation/CFMachPort.h>
#else				/* pearOS's header tree has no CFMachPort.h */
typedef struct __CFMachPort *CFMachPortRef;
typedef void (*CFMachPortCallBack)(CFMachPortRef, void *, CFIndex, void *);
CFMachPortRef CFMachPortCreateWithPort(CFAllocatorRef, mach_port_t, CFMachPortCallBack, void *, Boolean *);
CFRunLoopSourceRef CFMachPortCreateRunLoopSource(CFAllocatorRef, CFMachPortRef, CFIndex);
#endif

/*
 * The run loop takes the events of the registered port: aeInstallRunLoopDispatcher, which HIToolbox calls for an
 * application.  macOS 26.7.2 attaches to the run loop of the first caller, once, in the common modes and in a mode
 * "AppleEventReplies".  macOS also asks TCC about the sender on this path; ours does not yet.
 */
static void dispatch_message(CFMachPortRef port, void *msg, CFIndex size, void *info)
{
	(void)port, (void)size, (void)info;
	AEProcessMessage(msg);
}

static OSStatus dispatcher_status = memFullErr;

static void install_dispatcher(void)
{
	mach_port_t p = AEGetRegisteredMachPort();
	CFMachPortRef port = p ? CFMachPortCreateWithPort(NULL, p, dispatch_message, NULL, NULL) : NULL;
	CFRunLoopSourceRef source = port ? CFMachPortCreateRunLoopSource(NULL, port, 0) : NULL;
	if (!source)
		return;
	CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopCommonModes);
	CFRunLoopAddSource(CFRunLoopGetCurrent(), source, CFSTR("AppleEventReplies"));
	CFRelease(source);
	dispatcher_status = noErr;
}

AE_EXPORT OSStatus aeInstallRunLoopDispatcher(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, install_dispatcher);
	return dispatcher_status;
}
