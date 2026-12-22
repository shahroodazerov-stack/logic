/*
 This file is part of Darling.

 Copyright (C) 2019 Lubos Dolezel

 Darling is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Darling is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

/* The original BNNS layer interface. Every layer reads its input as float,
 * computes, applies its activation and stores; scratch memory belongs to the
 * filter, so applying one allocates nothing and runs on the calling thread. */
#include <BNNS/BNNS.h>
#include <half.h>
#include <float.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

/* What the stored values of one tensor look like. A vector is an image that is
 * one row high with one channel. */
typedef struct {
	size_t width, height, channels, row, image;
	BNNSDataType type;
	float scale, bias;
} Tensor;

typedef struct {
	enum { ACTIVATION, FULLY_CONNECTED, CONVOLUTION, POOLING } kind;
	Tensor in, out;
	size_t xStride, yStride, xPad, yPad, kWidth, kHeight;
	BNNSPoolingFunction pooling;
	BNNSLayerData weights, bias;
	BNNSActivation activation;
	bool ownsData;
	BNNSFree release;
	pthread_mutex_t lock; /* guards scratch */
	float *scratch; /* input, then output, densely packed */
} Filter;

static size_t typeSize(BNNSDataType type)
{
	switch (type) {
	case BNNSDataTypeInt8: case BNNSDataTypeUInt8: case BNNSDataTypeIndexed8:
		return 1;
	case BNNSDataTypeFloat16: case BNNSDataTypeInt16: case BNNSDataTypeUInt16:
		return 2;
	case BNNSDataTypeFloat32: case BNNSDataTypeInt32: case BNNSDataTypeUInt32:
		return 4;
	default:
		return 0;
	}
}

static bool isInteger(BNNSDataType type) { return type & (BNNSDataTypeIntBit | BNNSDataTypeUIntBit); }

static float load(const void *data, size_t i, BNNSDataType type, float scale, float bias, const float *table)
{
	switch (type) {
	case BNNSDataTypeFloat32: return ((const float *)data)[i];
	case BNNSDataTypeFloat16: return half_to_float(((const uint16_t *)data)[i]);
	case BNNSDataTypeIndexed8: return table[((const uint8_t *)data)[i]];
	case BNNSDataTypeInt8: return scale * ((const int8_t *)data)[i] + bias;
	case BNNSDataTypeInt16: return scale * ((const int16_t *)data)[i] + bias;
	case BNNSDataTypeInt32: return scale * (float)((const int32_t *)data)[i] + bias;
	case BNNSDataTypeUInt8: return scale * ((const uint8_t *)data)[i] + bias;
	case BNNSDataTypeUInt16: return scale * ((const uint16_t *)data)[i] + bias;
	case BNNSDataTypeUInt32: return scale * (float)((const uint32_t *)data)[i] + bias;
	default: return 0;
	}
}

static void storeInteger(void *data, size_t i, BNNSDataType type, double v)
{
#define SATURATE(T, lo, hi) ((T *)data)[i] = v <= (lo) ? (lo) : v >= (hi) ? (hi) : isnan(v) ? 0 : (T)lrint(v)
	switch (type) {
	case BNNSDataTypeInt8: SATURATE(int8_t, INT8_MIN, INT8_MAX); break;
	case BNNSDataTypeInt16: SATURATE(int16_t, INT16_MIN, INT16_MAX); break;
	case BNNSDataTypeInt32: SATURATE(int32_t, INT32_MIN, INT32_MAX); break;
	case BNNSDataTypeUInt8: SATURATE(uint8_t, 0, UINT8_MAX); break;
	case BNNSDataTypeUInt16: SATURATE(uint16_t, 0, UINT16_MAX); break;
	case BNNSDataTypeUInt32: SATURATE(uint32_t, 0, UINT32_MAX); break;
	default: break;
	}
#undef SATURATE
}

static void store(void *data, size_t i, const Tensor *t, float v)
{
	if (t->type == BNNSDataTypeFloat32)
		((float *)data)[i] = v;
	else if (t->type == BNNSDataTypeFloat16)
		((uint16_t *)data)[i] = float_to_half(v);
	else
		storeInteger(data, i, t->type, (double)v / t->scale - t->bias);
}

static size_t count(const Tensor *t) { return t->width * t->height * t->channels; }

static float weight(const BNNSLayerData *d, size_t i)
{
	return d->data ? load(d->data, i, d->data_type, d->data_scale, d->data_bias, d->data_table) : 0;
}

static float activate(const BNNSActivation *a, float x)
{
	switch (a->function) {
	case BNNSActivationFunctionRectifiedLinear: return x < 0 ? 0 : x;
	case BNNSActivationFunctionLeakyRectifiedLinear: return x < 0 ? a->alpha * x : x;
	case BNNSActivationFunctionSigmoid: return 1 / (1 + expf(-x));
	case BNNSActivationFunctionTanh: return tanhf(x);
	case BNNSActivationFunctionScaledTanh: return a->alpha * tanhf(x * a->beta);
	case BNNSActivationFunctionAbs: return fabsf(x);
	case BNNSActivationFunctionLinear: return a->alpha * x;
	case BNNSActivationFunctionClamp: return fminf(fmaxf(x, a->alpha), a->beta);
	default: return x;
	}
}

static void finish(const Filter *f, float *y, void *out)
{
	const BNNSActivation *a = &f->activation;
	const Tensor *t = &f->out;
	const size_t n = count(t);

	if (a->function == BNNSActivationFunctionSoftmax) {
		float top = -INFINITY, sum = 0;
		for (size_t i = 0; i < n; i++)
			top = fmaxf(top, y[i]);
		for (size_t i = 0; i < n; i++)
			sum += y[i] = expf(y[i] - top);
		for (size_t i = 0; i < n; i++)
			y[i] /= sum;
	}
	const bool integer = a->function == BNNSActivationFunctionIntegerLinearSaturate || a->function == BNNSActivationFunctionIntegerLinearSaturatePerChannel;
	for (size_t c = 0; c < t->channels; c++)
		for (size_t r = 0; r < t->height; r++)
			for (size_t x = 0; x < t->width; x++) {
				const float v = *y++;
				const size_t to = x + t->row * r + t->image * c;
				if (integer) {
					const bool each = a->function == BNNSActivationFunctionIntegerLinearSaturatePerChannel;
					const int64_t scale = each ? a->iscale_per_channel[c] : a->iscale;
					const int64_t offset = each ? a->ioffset_per_channel[c] : a->ioffset;
					const int shift = each ? a->ishift_per_channel[c] : a->ishift;
					storeInteger(out, to, t->type, (scale * (int64_t)v + offset) >> shift);
				} else {
					store(out, to, t, activate(a, v));
				}
			}
}

static void convolve(const Filter *f, const float *x, float *y)
{
	const Tensor *in = &f->in, *out = &f->out;

	for (size_t o = 0; o < out->channels; o++)
		for (size_t oy = 0; oy < out->height; oy++)
			for (size_t ox = 0; ox < out->width; ox++) {
				const bool pool = f->kind == POOLING, max = pool && f->pooling == BNNSPoolingFunctionMax;
				float sum = max ? -INFINITY : 0;
				for (size_t i = pool ? o : 0; i < (pool ? o + 1 : in->channels); i++)
					for (size_t ky = 0; ky < f->kHeight; ky++)
						for (size_t kx = 0; kx < f->kWidth; kx++) {
							const size_t px = ox * f->xStride + kx - f->xPad, py = oy * f->yStride + ky - f->yPad;
							/* Padding wraps to a huge index. It reads as zero. */
							const float v = px < in->width && py < in->height ? x[px + in->width * (py + in->height * i)] : 0;
							if (max)
								sum = fmaxf(sum, v);
							else
								sum += pool ? v : v * weight(&f->weights, kx + f->kWidth * (ky + f->kHeight * (i + in->channels * o)));
						}
				if (pool && !max)
					sum /= f->kWidth * f->kHeight;
				*y++ = sum + weight(&f->bias, o);
			}
}

int BNNSFilterApply(BNNSFilter filter, const void *in, void *out)
{
	Filter *f = filter;

	if (!f || !in || !out)
		return -1;
	pthread_mutex_lock(&f->lock);
	const Tensor *t = &f->in;
	float *x = f->scratch, *y = x + count(t), *p = x;
	for (size_t c = 0; c < t->channels; c++)
		for (size_t r = 0; r < t->height; r++)
			for (size_t i = 0; i < t->width; i++)
				*p++ = load(in, i + t->row * r + t->image * c, t->type, t->scale, t->bias, NULL);
	if (f->kind == ACTIVATION) {
		memcpy(y, x, count(t) * sizeof *x);
	} else if (f->kind == FULLY_CONNECTED) {
		for (size_t o = 0; o < f->out.width; o++) {
			float sum = weight(&f->bias, o);
			for (size_t i = 0; i < t->width; i++)
				sum += x[i] * weight(&f->weights, i + t->width * o);
			y[o] = sum;
		}
	} else {
		convolve(f, x, y);
	}
	finish(f, y, out);
	pthread_mutex_unlock(&f->lock);
	return 0;
}

int BNNSFilterApplyBatch(BNNSFilter filter, size_t batch, const void *in, size_t inStride, void *out, size_t outStride)
{
	const Filter *f = filter;

	if (!f || !in || !out)
		return -1;
	for (size_t i = 0; i < batch; i++)
		if (BNNSFilterApply(filter, (const char *)in + i * inStride * typeSize(f->in.type), (char *)out + i * outStride * typeSize(f->out.type)))
			return -1;
	return 0;
}

static bool validTensor(const Tensor *t)
{
	return t->width && t->height && t->channels && t->row >= t->width && t->image / t->row >= t->height &&
		typeSize(t->type) && t->type != BNNSDataTypeIndexed8 && !(isInteger(t->type) && t->scale == 0);
}

static bool validData(const BNNSLayerData *d, bool required)
{
	if (!d->data)
		return !required;
	return typeSize(d->data_type) && (d->data_type != BNNSDataTypeIndexed8 || d->data_table);
}

static bool validActivation(const Filter *f)
{
	const BNNSActivation *a = &f->activation;

	switch (a->function) {
	case BNNSActivationFunctionIntegerLinearSaturatePerChannel:
		if (!a->iscale_per_channel || !a->ioffset_per_channel || !a->ishift_per_channel)
			return false;
	case BNNSActivationFunctionIntegerLinearSaturate:
		return isInteger(f->out.type);
	case BNNSActivationFunctionSoftmax:
		return f->kind == ACTIVATION || f->kind == FULLY_CONNECTED;
	default:
		return (unsigned)a->function <= BNNSActivationFunctionClamp;
	}
}

static bool copy(BNNSAlloc alloc, const void **data, size_t size)
{
	void *mine;

	if (!*data)
		return true;
	if (alloc(&mine, 64, size)) {
		*data = NULL;
		return false;
	}
	memcpy(mine, *data, size);
	*data = mine;
	return true;
}

static bool copyLayer(BNNSAlloc alloc, BNNSLayerData *d, size_t n)
{
	if (d->data_type != BNNSDataTypeIndexed8 || !d->data)
		d->data_table = NULL;
	const bool data = copy(alloc, &d->data, n * typeSize(d->data_type));
	return copy(alloc, (const void **)&d->data_table, 256 * sizeof(float)) && data;
}

void BNNSFilterDestroy(BNNSFilter filter)
{
	Filter *f = filter;

	if (!f)
		return;
	const BNNSFree release = f->release;
	const void *owned[] = { f->scratch, f->activation.iscale_per_channel, f->activation.ioffset_per_channel, f->activation.ishift_per_channel,
		f->ownsData ? f->weights.data : NULL, f->ownsData ? f->weights.data_table : NULL, f->ownsData ? f->bias.data : NULL, f->ownsData ? f->bias.data_table : NULL };
	for (size_t i = 0; i < sizeof owned / sizeof *owned; i++)
		if (owned[i])
			release((void *)owned[i]);
	pthread_mutex_destroy(&f->lock);
	release(f);
}

static BNNSFilter create(const Filter *layer, size_t weights, const BNNSFilterParameters *p)
{
	const BNNSAlloc alloc = p && p->alloc_memory ? p->alloc_memory : posix_memalign;
	Filter *f;

	if (!validTensor(&layer->in) || !validTensor(&layer->out) || !validActivation(layer) ||
	    !validData(&layer->weights, weights) || !validData(&layer->bias, false))
		return NULL;
	if (alloc((void **)&f, 64, sizeof *f))
		return NULL;
	*f = *layer;
	f->ownsData = !(p && p->flags & BNNSFlagsUseClientPtr);
	f->release = p && p->free_memory ? p->free_memory : free;
	pthread_mutex_init(&f->lock, NULL);
	bool ok = !alloc((void **)&f->scratch, 64, (count(&f->in) + count(&f->out)) * sizeof(float));
	if (!ok)
		f->scratch = NULL;
	if (f->ownsData) {
		/* Not short-circuited: every pointer must become ours or NULL. */
		ok &= copyLayer(alloc, &f->weights, weights);
		ok &= copyLayer(alloc, &f->bias, f->kind == FULLY_CONNECTED ? f->out.width : f->out.channels);
	}
	BNNSActivation *a = &f->activation;
	if (a->function != BNNSActivationFunctionIntegerLinearSaturatePerChannel)
		a->iscale_per_channel = a->ioffset_per_channel = a->ishift_per_channel = NULL;
	ok &= copy(alloc, (const void **)&a->iscale_per_channel, f->out.channels * sizeof(int32_t));
	ok &= copy(alloc, (const void **)&a->ioffset_per_channel, f->out.channels * sizeof(int32_t));
	ok &= copy(alloc, (const void **)&a->ishift_per_channel, f->out.channels * sizeof(int32_t));
	if (!ok) {
		BNNSFilterDestroy(f);
		return NULL;
	}
	return f;
}

static Tensor image(const BNNSImageStackDescriptor *d)
{
	return (Tensor){ d->width, d->height, d->channels, d->row_stride, d->image_stride, d->data_type, d->data_scale, d->data_bias };
}
static Tensor vector(const BNNSVectorDescriptor *d)
{
	return (Tensor){ d->size, 1, 1, d->size, d->size, d->data_type, d->data_scale, d->data_bias };
}

/* The number of positions a kernel takes along one axis, or 0. */
static size_t positions(size_t size, size_t pad, size_t kernel, size_t stride)
{
	return kernel && stride && size + 2 * pad >= kernel ? (size + 2 * pad - kernel) / stride + 1 : 0;
}
static bool fits(const Filter *f)
{
	return f->out.width == positions(f->in.width, f->xPad, f->kWidth, f->xStride) &&
		f->out.height == positions(f->in.height, f->yPad, f->kHeight, f->yStride);
}

#define SPATIAL(p) .xStride = (p)->x_stride, .yStride = (p)->y_stride, .xPad = (p)->x_padding, .yPad = (p)->y_padding, \
	.kWidth = (p)->k_width, .kHeight = (p)->k_height, .bias = (p)->bias, .activation = (p)->activation

BNNSFilter BNNSFilterCreateConvolutionLayer(const BNNSImageStackDescriptor *in, const BNNSImageStackDescriptor *out, const BNNSConvolutionLayerParameters *p, const BNNSFilterParameters *params)
{
	if (!in || !out || !p)
		return NULL;
	const Filter f = { .kind = CONVOLUTION, .in = image(in), .out = image(out), SPATIAL(p), .weights = p->weights };
	if (p->in_channels != in->channels || p->out_channels != out->channels || !fits(&f))
		return NULL;
	return create(&f, p->k_width * p->k_height * p->in_channels * p->out_channels, params);
}

BNNSFilter BNNSFilterCreatePoolingLayer(const BNNSImageStackDescriptor *in, const BNNSImageStackDescriptor *out, const BNNSPoolingLayerParameters *p, const BNNSFilterParameters *params)
{
	if (!in || !out || !p)
		return NULL;
	const Filter f = { .kind = POOLING, .in = image(in), .out = image(out), SPATIAL(p), .pooling = p->pooling_function };
	if (p->in_channels != in->channels || p->out_channels != out->channels || in->channels != out->channels ||
	    (unsigned)p->pooling_function > BNNSPoolingFunctionAverage || !fits(&f))
		return NULL;
	return create(&f, 0, params);
}

BNNSFilter BNNSFilterCreateFullyConnectedLayer(const BNNSVectorDescriptor *in, const BNNSVectorDescriptor *out, const BNNSFullyConnectedLayerParameters *p, const BNNSFilterParameters *params)
{
	if (!in || !out || !p || p->in_size != in->size || p->out_size != out->size)
		return NULL;
	const Filter f = { .kind = FULLY_CONNECTED, .in = vector(in), .out = vector(out), .weights = p->weights, .bias = p->bias, .activation = p->activation };
	return create(&f, in->size * out->size, params);
}

BNNSFilter BNNSFilterCreateVectorActivationLayer(const BNNSVectorDescriptor *in, const BNNSVectorDescriptor *out, const BNNSActivation *activation, const BNNSFilterParameters *params)
{
	if (!in || !out || !activation || in->size != out->size)
		return NULL;
	const Filter f = { .kind = ACTIVATION, .in = vector(in), .out = vector(out), .activation = *activation };
	return create(&f, 0, params);
}
