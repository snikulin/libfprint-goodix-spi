// SPDX-License-Identifier: LGPL-2.1-or-later
/* Copyright (C) 2026 Sergey Nikulin */
/* Exercise the real listener with an eventfd in place of the GPIO request. */
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <glib.h>
#include "gdix51c0-listener.h"
#include "gdix51c0-proto.h"

typedef struct
{
  guint8   cmd;
  gboolean keep_irq_high;
} MockPacket;

static int irq_fd;
static GMutex lock;
static GCond changed;
static gboolean irq_high, edge_consumed;
static unsigned int poll_entries, edge_poll_seq, spi_reads;
static MockPacket mock_packets[4];
static unsigned int mock_count, mock_index;

int __real_poll (struct pollfd *, nfds_t, int);
int __wrap_poll (struct pollfd *, nfds_t, int);

int
__wrap_poll (struct pollfd *fds, nfds_t count, int timeout)
{
  g_mutex_lock (&lock);
  poll_entries++;
  g_cond_broadcast (&changed);
  g_mutex_unlock (&lock);
  return __real_poll (fds, count, timeout);
}

int
gpiod_line_request_get_fd (struct gpiod_line_request *request)
{
  (void) request;
  return irq_fd;
}

enum gpiod_line_value
gpiod_line_request_get_value (struct gpiod_line_request *request, unsigned int offset)
{
  gboolean high;
  (void) request; (void) offset;
  g_mutex_lock (&lock);
  high = irq_high;
  g_mutex_unlock (&lock);
  return high ? GPIOD_LINE_VALUE_ACTIVE : GPIOD_LINE_VALUE_INACTIVE;
}

int
gpiod_line_request_read_edge_events (struct gpiod_line_request *request,
                                     struct gpiod_edge_event_buffer *buffer,
                                     size_t max_events)
{
  uint64_t value;
  (void) request; (void) buffer; (void) max_events;
  g_assert_cmpint (read (irq_fd, &value, sizeof value), ==, sizeof value);
  g_mutex_lock (&lock);
  edge_consumed = TRUE;
  edge_poll_seq = poll_entries;
  g_cond_broadcast (&changed);
  g_mutex_unlock (&lock);
  return 1;
}

guint8 *
gdix51c0_spi_peek_packet (int spi_fd, guint8 *type, gsize *len, GError **error)
{
  guint8 *packet = g_malloc (1);
  MockPacket pkt;
  (void) spi_fd; (void) error;
  g_mutex_lock (&lock);
  g_assert_cmpuint (mock_index, <, mock_count);
  pkt = mock_packets[mock_index++];
  spi_reads++;
  irq_high = pkt.keep_irq_high;
  g_cond_broadcast (&changed);
  g_mutex_unlock (&lock);
  *type = 0xa0;
  *len = 1;
  packet[0] = pkt.cmd;
  return packet;
}

G_GNUC_NORETURN gboolean
gdix51c0_spi_write (FpDevice *dev, int fd, guint8 type, const guint8 *payload,
                    gsize len, GError **error)
{
  (void) dev; (void) fd; (void) type; (void) payload; (void) len; (void) error;
  g_assert_not_reached ();
}

static void
wait_for (gboolean (*predicate) (void))
{
  gint64 deadline = g_get_monotonic_time () + 2 * G_TIME_SPAN_SECOND;
  while (!predicate ())
    g_assert_true (g_cond_wait_until (&changed, &lock, deadline));
}
static gboolean started (void) { return poll_entries >= 1; }
static gboolean edge_processed (void) { return edge_consumed && poll_entries > edge_poll_seq; }

static void
reset_mock (const MockPacket *packets, unsigned int count)
{
  g_mutex_lock (&lock);
  irq_high = FALSE;
  edge_consumed = FALSE;
  poll_entries = 0;
  edge_poll_seq = 0;
  spi_reads = 0;
  mock_count = count;
  mock_index = 0;
  for (unsigned int i = 0; i < count; i++)
    mock_packets[i] = packets[i];
  g_mutex_unlock (&lock);
}

static void
test_suppress_wakeup (void)
{
  static const MockPacket packets[] = {
    { .cmd = 0x32, .keep_irq_high = FALSE },
  };
  GError *error = NULL;
  Gdix51c0Listener *listener;
  guint8 *packet;
  gsize len = 0;
  uint64_t edge = 1;

  reset_mock (packets, G_N_ELEMENTS (packets));
  irq_fd = eventfd (0, EFD_CLOEXEC);
  g_assert_cmpint (irq_fd, >=, 0);
  listener = gdix51c0_listener_new (NULL, -1, NULL, 0, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (listener);

  g_mutex_lock (&lock);
  wait_for (started);
  g_mutex_unlock (&lock);
  gdix51c0_listener_set_suppress (listener, TRUE);
  g_mutex_lock (&lock);
  irq_high = TRUE;
  g_assert_cmpint (write (irq_fd, &edge, sizeof edge), ==, sizeof edge);
  /* The next poll proves the listener finished handling the only edge. */
  wait_for (edge_processed);
  g_assert_cmpuint (spi_reads, ==, 0);
  g_mutex_unlock (&lock);

  gdix51c0_listener_set_suppress (listener, FALSE);
  packet = gdix51c0_listener_await (listener, 0x32, 2 * G_TIME_SPAN_SECOND, &len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (packet);
  g_assert_cmpuint (len, ==, 1);
  g_assert_cmpuint (packet[0], ==, 0x32);
  g_free (packet);
  gdix51c0_listener_free (listener);
  g_assert_cmpuint (spi_reads, ==, 1);
  close (irq_fd);
}

static void
test_suppress_after_ack (void)
{
  static const MockPacket packets[] = {
    { .cmd = 0xb0, .keep_irq_high = TRUE },
    { .cmd = 0x17, .keep_irq_high = FALSE },
  };
  GError *error = NULL;
  Gdix51c0Listener *listener;
  guint8 *packet;
  gsize len = 0;
  uint64_t edge = 1;

  reset_mock (packets, G_N_ELEMENTS (packets));
  irq_fd = eventfd (0, EFD_CLOEXEC);
  g_assert_cmpint (irq_fd, >=, 0);
  listener = gdix51c0_listener_new (NULL, -1, NULL, 0, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (listener);

  g_mutex_lock (&lock);
  wait_for (started);
  g_mutex_unlock (&lock);

  gdix51c0_listener_arm_suppress_after_ack (listener, TRUE);
  g_mutex_lock (&lock);
  irq_high = TRUE;
  g_assert_cmpint (write (irq_fd, &edge, sizeof edge), ==, sizeof edge);
  g_mutex_unlock (&lock);

  packet = gdix51c0_listener_await (listener, 0xb0, 2 * G_TIME_SPAN_SECOND, &len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (packet);
  g_assert_cmpuint (len, ==, 1);
  g_assert_cmpuint (packet[0], ==, 0xb0);
  g_free (packet);

  /* Listener must stop reading immediately after 0xb0 even while IRQ stays high. */
  g_mutex_lock (&lock);
  wait_for (edge_processed);
  g_assert_cmpuint (spi_reads, ==, 1);
  g_assert_true (irq_high);
  g_mutex_unlock (&lock);

  gdix51c0_listener_set_suppress (listener, FALSE);
  packet = gdix51c0_listener_await (listener, 0x17, 2 * G_TIME_SPAN_SECOND, &len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (packet);
  g_assert_cmpuint (len, ==, 1);
  g_assert_cmpuint (packet[0], ==, 0x17);
  g_free (packet);

  gdix51c0_listener_free (listener);
  g_assert_cmpuint (spi_reads, ==, 2);
  g_assert_false (irq_high);
  close (irq_fd);
}

int
main (void)
{
  g_setenv ("GDIX51C0_LISTENER_POLL", "0", TRUE);
  test_suppress_wakeup ();
  test_suppress_after_ack ();
  return 0;
}
