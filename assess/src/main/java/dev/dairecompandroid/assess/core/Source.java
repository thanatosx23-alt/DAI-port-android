package dev.dairecompandroid.assess.core;

import java.io.Closeable;
import java.io.EOFException;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;

/**
 * Random access to a disc image or a loose file. On Android it wraps the FileChannel of
 * a document the player picked (ParcelFileDescriptor); on a desktop JVM, a plain file.
 * Positional reads only, so several analysis threads can share one source.
 */
public final class Source implements Closeable {
    private final FileChannel channel;
    private final Closeable owner;
    private final String name;

    public Source(FileChannel channel, Closeable owner, String name) {
        this.channel = channel;
        this.owner = owner;
        this.name = name;
    }

    public static Source open(java.io.File file) throws IOException {
        java.io.RandomAccessFile raf = new java.io.RandomAccessFile(file, "r");
        return new Source(raf.getChannel(), raf, file.getName());
    }

    public String name() {
        return name;
    }

    public long size() throws IOException {
        return channel.size();
    }

    /** Reads exactly {@code length} bytes at {@code position}, or throws. */
    public void readFully(long position, byte[] buffer, int offset, int length) throws IOException {
        ByteBuffer target = ByteBuffer.wrap(buffer, offset, length);
        long at = position;
        while (target.hasRemaining()) {
            int n = channel.read(target, at);
            if (n < 0) {
                throw new EOFException(name + ": read past the end at " + at);
            }
            at += n;
        }
    }

    public byte[] read(long position, int length) throws IOException {
        byte[] out = new byte[length];
        readFully(position, out, 0, length);
        return out;
    }

    @Override
    public void close() throws IOException {
        channel.close();
        if (owner != null) {
            owner.close();
        }
    }
}
