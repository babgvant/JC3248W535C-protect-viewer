import asyncio
import contextlib
import hmac
import itertools
import logging
import os
import random
import time

from aiohttp import web
from media import JPEGFrames, command
from config import load_config

LOG = logging.getLogger('gateway')
CFG = web.AppKey('config', dict)
WORKERS = web.AppKey('workers', dict)
ADMISSION = web.AppKey('admission', asyncio.Lock)
CONNECTION_IDS = itertools.count(1)


class StreamWriteTimeout(asyncio.TimeoutError):
    def __init__(self, buffered_bytes):
        self.buffered_bytes = buffered_bytes
        super().__init__()


class Worker:
    def __init__(self, camera, idle, spawn=asyncio.create_subprocess_exec):
        self.camera, self.idle, self.spawn = camera, idle, spawn
        self.clients = set()
        self.task = None
        self.proc = None
        self.stop_timer = None
        self.latest = None
        self.sequence = 0
        self.failures = 0
        self.last_frame = 0

    def subscribe(self):
        if self.stop_timer:
            self.stop_timer.cancel(); self.stop_timer = None
        q = asyncio.Queue(maxsize=1)
        self.clients.add(q)
        if self.task is None: self.start()
        # Do not send cached frames to new subscribers.
        return q

    def start(self):
        self.task = asyncio.create_task(self.run())
        self.task.add_done_callback(self.finished)

    def finished(self, task):
        if self.task is not task: return
        self.task = None
        if not task.cancelled() and task.exception() is not None:
            LOG.error('camera=%s worker failed (%s)', self.camera['id'], type(task.exception()).__name__)
            return  # HTTP source timeout/reconnect can retry without a hot restart loop.
        # Covers cancellation before coroutine entry as well as late subscribers.
        if self.clients: self.start()

    def unsubscribe(self, q):
        self.clients.discard(q)
        if not self.clients and self.stop_timer is None:
            self.stop_timer = asyncio.get_running_loop().call_later(
                self.idle, self.request_stop)

    def request_stop(self):
        self.stop_timer = None
        if self.task and not self.task.cancelling():
            self.task.cancel()

    async def terminate(self):
        if self.proc:
            if self.proc.returncode is None:
                with contextlib.suppress(ProcessLookupError): self.proc.terminate()
                try:
                    await asyncio.wait_for(self.proc.wait(), 2)
                except asyncio.TimeoutError:
                    with contextlib.suppress(ProcessLookupError): self.proc.kill()
            await self.proc.wait()
            self.proc = None

    async def run(self):
        delay = 1
        try:
            while True:
                try:
                    self.proc = await self.spawn(*command(self.camera, self.camera['url']),
                                                 stdout=asyncio.subprocess.PIPE,
                                                 stderr=asyncio.subprocess.DEVNULL,
                                                 limit=65536)
                    parser = JPEGFrames()
                    while True:
                        data = await asyncio.wait_for(self.proc.stdout.read(16384), 8)
                        if not data: raise RuntimeError('source ended')
                        for frame in parser.feed(data):
                            self.sequence += 1
                            self.last_frame = time.monotonic()
                            self.latest = frame
                            delay = 1
                            for q in tuple(self.clients):
                                if q.full(): q.get_nowait()
                                q.put_nowait((self.sequence, self.last_frame, frame))
                except (OSError, RuntimeError, ValueError, asyncio.TimeoutError) as exc:
                    self.failures += 1
                    reason = ('source_read_timeout' if isinstance(exc, asyncio.TimeoutError) else
                              'source_process_error' if isinstance(exc, OSError) else
                              'invalid_jpeg' if isinstance(exc, ValueError) else 'source_ended')
                    LOG.warning('camera=%s source unavailable reason=%s ffmpeg_returncode=%s retry_s=%.1f',
                                self.camera['id'], reason, self.proc.returncode if self.proc else None, delay)
                finally:
                    await self.terminate()
                await asyncio.sleep(delay + random.uniform(0, delay / 4))
                delay = min(30, delay * 2)
        finally:
            await self.terminate()
            self.latest = None

    async def close(self):
        if self.stop_timer: self.stop_timer.cancel(); self.stop_timer = None
        self.clients.clear()
        if self.task:
            if not self.task.cancelling(): self.task.cancel()
            with contextlib.suppress(asyncio.CancelledError): await self.task


@web.middleware
async def auth(request, handler):
    if request.path != '/healthz' and not hmac.compare_digest(
            request.headers.get('Authorization', '').encode(), ('Bearer ' + request.app[CFG]['token']).encode()):
        raise web.HTTPUnauthorized()
    return await handler(request)


async def next_frame(q, request, timeout):
    end = asyncio.get_running_loop().time() + timeout
    while True:
        if request.transport is None or request.transport.is_closing(): raise ConnectionError()
        remaining = end - asyncio.get_running_loop().time()
        if remaining <= 0: raise asyncio.TimeoutError()
        try: return await asyncio.wait_for(q.get(), min(.25, remaining))
        except asyncio.TimeoutError: continue


async def bounded_write(response, request, data):
    task = asyncio.create_task(response.write(data))
    try:
        done, _ = await asyncio.wait({task}, timeout=1)
        if not done:
            buffered_bytes = request.transport.get_write_buffer_size() if request.transport else 0
            if request.transport: request.transport.abort()
            with contextlib.suppress(ConnectionError): await task
            raise StreamWriteTimeout(buffered_bytes)
        await task
    finally:
        if not task.done():
            if request.transport: request.transport.abort()
        with contextlib.suppress(ConnectionError, asyncio.CancelledError): await task


async def stream(request):
    app = request.app
    worker = app[WORKERS].get(request.match_info['id'])
    if worker is None: raise web.HTTPNotFound()
    async with app[ADMISSION]:
        if sum(len(w.clients) for w in app[WORKERS].values()) >= app[CFG]['max_clients']:
            raise web.HTTPServiceUnavailable(text='viewer limit')
        if worker.task is None and sum(w.task is not None for w in app[WORKERS].values()) >= app[CFG]['max_workers']:
            # Reclaim unused grace-period workers before admitting a switch.
            for w in app[WORKERS].values():
                if w.task and not w.clients: await w.close()
            if sum(w.task is not None for w in app[WORKERS].values()) >= app[CFG]['max_workers']:
                raise web.HTTPServiceUnavailable(text='worker limit')
        q = worker.subscribe()
    connection_id = next(CONNECTION_IDS)
    peer = request.remote or '-'
    started = time.monotonic()
    phase, reason, error_type, error_number = 'prepare', 'internal_error', '-', None
    frames_sent = bytes_sent = last_sequence = attempted_sequence = 0
    last_write_ms = max_write_ms = 0
    buffered_bytes = None
    LOG.info('camera=%s connection=%s peer=%s event=stream_open', worker.camera['id'], connection_id, peer)
    response = web.StreamResponse(headers={'Content-Type': 'multipart/x-mixed-replace; boundary=frame',
                                          'Cache-Control': 'no-store', 'X-Accel-Buffering': 'no'})
    try:
        await response.prepare(request)
        if request.transport is None: raise ConnectionError()
        request.transport.set_write_buffer_limits(high=32768, low=8192)
        phase = 'wait_first_frame'
        item = await next_frame(q, request, app[CFG].get('source_timeout', 8))
        while True:
            seq, stamp, frame = item
            attempted_sequence = seq
            if time.monotonic() - stamp > 1:
                reason = 'stale_queued_frame'
                raise asyncio.TimeoutError()
            header = (f'--frame\r\nContent-Type: image/jpeg\r\nContent-Length: {len(frame)}\r\n'
                      f'X-Sequence: {seq}\r\n\r\n').encode()
            phase = 'write_frame'
            write_started = time.monotonic()
            data = header + frame + b'\r\n'
            try:
                await bounded_write(response, request, data)
            finally:
                last_write_ms = (time.monotonic() - write_started) * 1000
                max_write_ms = max(max_write_ms, last_write_ms)
            frames_sent += 1
            bytes_sent += len(data)
            last_sequence = seq
            phase = 'wait_next_frame'
            item = await next_frame(q, request, 4)
    except (ConnectionError, asyncio.TimeoutError) as exc:
        error_type, error_number = type(exc).__name__, getattr(exc, 'errno', None)
        if isinstance(exc, StreamWriteTimeout):
            reason = 'client_write_timeout'
            buffered_bytes = exc.buffered_bytes
        elif isinstance(exc, ConnectionError):
            reason = 'client_connection_error'
        elif reason != 'stale_queued_frame':
            reason = 'source_start_timeout' if phase == 'wait_first_frame' else 'source_stall_timeout'
        if not response.prepared: raise web.HTTPBadGateway(text='source unavailable')
        if request.transport: request.transport.close()
    except asyncio.CancelledError:
        reason = 'handler_cancelled'
        raise
    except Exception as exc:
        error_type, error_number = type(exc).__name__, getattr(exc, 'errno', None)
        raise
    finally:
        worker.unsubscribe(q)
        if buffered_bytes is None:
            buffered_bytes = request.transport.get_write_buffer_size() if request.transport else 0
        age = time.monotonic() - worker.last_frame if worker.last_frame else -1
        LOG.info('camera=%s connection=%s peer=%s event=stream_close reason=%s phase=%s '
                 'duration_s=%.3f frames_sent=%s bytes_sent=%s last_sequence=%s attempted_sequence=%s '
                 'last_write_ms=%.1f max_write_ms=%.1f buffered_bytes=%s source_age_s=%.3f '
                 'source_failures=%s error_type=%s errno=%s',
                 worker.camera['id'], connection_id, peer, reason, phase, time.monotonic()-started,
                 frames_sent, bytes_sent, last_sequence, attempted_sequence, last_write_ms, max_write_ms,
                 buffered_bytes, age, worker.failures, error_type, error_number)
    return response


def create_app(cfg, spawn=asyncio.create_subprocess_exec):
    app = web.Application(middlewares=[auth], client_max_size=1024)
    app[CFG] = cfg
    app[WORKERS] = {c['id']: Worker(c, cfg['idle_seconds'], spawn) for c in cfg['cameras']}
    app[ADMISSION] = asyncio.Lock()
    async def health(_): return web.json_response({'status': 'ok'})
    async def cameras(_):
        return web.json_response({'cameras': [{'id': c['id'], 'name': c['name'], 'orientation': c.get('orientation', 'landscape')} for c in cfg['cameras']]})
    async def metrics(_):
        return web.json_response({k: {'clients': len(w.clients), 'running': w.task is not None,
                                     'frames': w.sequence, 'failures': w.failures,
                                     'frame_age_s': time.monotonic()-w.last_frame if w.last_frame else None}
                                  for k,w in app[WORKERS].items()})
    async def shutdown(_): await asyncio.gather(*(w.close() for w in app[WORKERS].values()))
    app.router.add_get('/healthz', health)
    app.router.add_get('/v1/cameras', cameras)
    app.router.add_get('/v1/diagnostics', metrics)
    app.router.add_get('/v1/stream/{id}', stream)
    app.on_shutdown.append(shutdown)
    return app


if __name__ == '__main__':
    logging.basicConfig(level=logging.INFO, format='%(asctime)s %(levelname)s %(name)s %(message)s',
                        datefmt='%Y-%m-%dT%H:%M:%S%z')
    # Disable access logging: never log credentials or source URLs.
    web.run_app(create_app(load_config(os.getenv('VIEWER_CONFIG', '/config/config.json'))),
                host='0.0.0.0', port=8080, access_log=None, shutdown_timeout=5)
