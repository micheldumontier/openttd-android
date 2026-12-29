package org.openttd.android;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;

/** Software rasterizer for Diorama's cached panel textures. Native code owns the layout and hit tests. */
final class DioramaCanvas {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
    private final Path path = new Path();
    private final ArrayDeque<Paint> stack = new ArrayDeque<>();
    private Bitmap bitmap;
    private int[] pixels;

    int[] draw(ByteBuffer b, int width, int height) {
        b.order(ByteOrder.nativeOrder());
        if (bitmap == null || bitmap.getWidth() < width || bitmap.getHeight() < height) {
            if (bitmap != null) bitmap.recycle();
            bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        }
        if (pixels == null || pixels.length < width * height) pixels = new int[width * height];
        Canvas c = new Canvas(bitmap);
        c.clipRect(0,0,width,height);
        c.drawColor(0, android.graphics.PorterDuff.Mode.CLEAR);
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeJoin(Paint.Join.ROUND);
        paint.setTypeface(Typeface.DEFAULT_BOLD);
        path.reset();
        stack.clear();
        while (b.hasRemaining()) {
            int op = b.get();
            paint.setStyle(Paint.Style.FILL);
            switch (op) {
                case 1: paint.setColor(0xff000000 | (int)b.getFloat()); break;
                case 2: case 14: case 15: case 16: case 17: {
                    float x=b.getFloat(), y=b.getFloat(), right=x+b.getFloat(), bottom=y+b.getFloat();
                    if (op==2) {
                        float r=b.getFloat();
                        c.drawRoundRect(x,y,right,bottom,r,r,paint);
                    } else if (op==16) c.clipRect(x,y,right,bottom);
                    else if (op==17) c.drawRect(x,y,right,bottom,paint);
                    else {
                        if (op==15) paint.setStyle(Paint.Style.STROKE);
                        c.drawOval(x,y,right,bottom,paint);
                    }
                    break;
                }
                case 3: {
                    float x=b.getFloat(), y=b.getFloat(), size=b.getFloat(), limit=b.getFloat();
                    boolean left=b.getFloat()!=0;
                    byte[] utf8=new byte[(int)b.getFloat()];
                    b.get(utf8);
                    String text=new String(utf8,StandardCharsets.UTF_8);
                    paint.setTextSize(size);
                    paint.setTextAlign(left ? Paint.Align.LEFT : Paint.Align.CENTER);
                    float measured=paint.measureText(text);
                    if (measured>limit && limit>0) paint.setTextSize(size*limit/measured);
                    c.drawText(text,x,y-(paint.ascent()+paint.descent())/2,paint);
                    break;
                }
                case 4: c.save(); stack.push(new Paint(paint)); break;
                case 5: c.restore(); paint.set(stack.pop()); break;
                case 6: c.translate(b.getFloat(),b.getFloat()); break;
                case 7: c.scale(b.getFloat(),b.getFloat()); break;
                case 8: c.rotate((float)Math.toDegrees(b.getFloat())); break;
                case 9: paint.setStrokeWidth(b.getFloat()); break;
                case 10: path.moveTo(b.getFloat(),b.getFloat()); break;
                case 11: path.lineTo(b.getFloat(),b.getFloat()); break;
                case 12:
                    paint.setStyle(Paint.Style.STROKE);
                    c.drawPath(path,paint);
                    path.rewind();
                    break;
                case 13: {
                    float x=b.getFloat(), y=b.getFloat(), r=b.getFloat(), start=b.getFloat(), end=b.getFloat();
                    path.arcTo(x-r,y-r,x+r,y+r,(float)Math.toDegrees(start),(float)Math.toDegrees(end-start),false);
                    break;
                }
                default: throw new IllegalStateException("Unknown panel command "+op);
            }
        }
        bitmap.getPixels(pixels,0,width,0,0,width,height);
        return pixels;
    }
}
