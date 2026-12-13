// SPDX-License-Identifier: LGPL-2.1-or-later
/* Copyright (C) 2026 Sergey Nikulin */
/* Exercise the real listener with an eventfd in place of the GPIO request. */
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <glib.h>
#include "gdix51c0-listener.h"
#include "gdix51c0-proto.h"

static int irq_fd;
static GMutex lock;
static GCond changed;
static gboolean irq_high, edge_consumed;
static unsigned int poll_entries, spi_reads;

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
  g_cond_broadcast (&changed);
  g_mutex_unlock (&lock);
  return 1;
}

guint8 *
gdix51c0_spi_peek_packet (int spi_fd, guint8 *type, gsize *len, GError **error)
{
  guint8 *packet = g_malloc (1);
  (void) spi_fd; (void) error;
  g_mutex_lock (&lock);
  spi_reads++;
  irq_high = FALSE;
  g_cond_broadcast (&changed);
  g_mutex_unlock (&lock);
  *type = 0xa0;
  *len = 1;
  packet[0] = 0x32;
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
static gboolean edge_processed (void) { return edge_consumed && poll_entries >= 2; }

int
main (void)
{
  GError *error = NULL;
  Gdix51c0Listener *listener;
  guint8 *packet;
  gsize len = 0;
  uint64_t edge = 1;

  g_setenv ("GDIX51C0_LISTENER_POLL", "0", TRUE);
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
  return 0;
}
