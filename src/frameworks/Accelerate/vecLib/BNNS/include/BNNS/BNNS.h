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

#ifndef _BNNS_H_
#define _BNNS_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The original layer interface (macOS 10.12 and 10.13). */

typedef enum {
	BNNSDataTypeFloatBit = 0x10000,
	BNNSDataTypeFloat16 = BNNSDataTypeFloatBit | 16,
	BNNSDataTypeFloat32 = BNNSDataTypeFloatBit | 32,
	BNNSDataTypeIntBit = 0x20000,
	BNNSDataTypeInt8 = BNNSDataTypeIntBit | 8,
	BNNSDataTypeInt16 = BNNSDataTypeIntBit | 16,
	BNNSDataTypeInt32 = BNNSDataTypeIntBit | 32,
	BNNSDataTypeUIntBit = 0x40000,
	BNNSDataTypeUInt8 = BNNSDataTypeUIntBit | 8,
	BNNSDataTypeUInt16 = BNNSDataTypeUIntBit | 16,
	BNNSDataTypeUInt32 = BNNSDataTypeUIntBit | 32,
	BNNSDataTypeIndexedBit = 0x80000,
	BNNSDataTypeIndexed8 = BNNSDataTypeIndexedBit | 8
} BNNSDataType;

typedef enum {
	BNNSActivationFunctionIdentity,
	BNNSActivationFunctionRectifiedLinear,
	BNNSActivationFunctionLeakyRectifiedLinear,
	BNNSActivationFunctionSigmoid,
	BNNSActivationFunctionTanh,
	BNNSActivationFunctionScaledTanh,
	BNNSActivationFunctionAbs,
	BNNSActivationFunctionLinear,
	BNNSActivationFunctionClamp,
	BNNSActivationFunctionIntegerLinearSaturate,
	BNNSActivationFunctionIntegerLinearSaturatePerChannel,
	BNNSActivationFunctionSoftmax
} BNNSActivationFunction;

typedef enum {
	BNNSPoolingFunctionMax,
	BNNSPoolingFunctionAverage
} BNNSPoolingFunction;

typedef enum {
	BNNSFlagsUseClientPtr = 1 /* weights and bias outlive the filter: do not copy them */
} BNNSFlags;

typedef int (*BNNSAlloc)(void **memptr, size_t alignment, size_t size);
typedef void (*BNNSFree)(void *ptr);
typedef void *BNNSFilter;

typedef struct {
	size_t width, height, channels;
	size_t row_stride, image_stride;
	BNNSDataType data_type;
	float data_scale, data_bias;
} BNNSImageStackDescriptor;

typedef struct {
	size_t size;
	BNNSDataType data_type;
	float data_scale, data_bias;
} BNNSVectorDescriptor;

typedef struct {
	const void *data;
	BNNSDataType data_type;
	float data_scale, data_bias;
	const float *data_table;
} BNNSLayerData;

typedef struct {
	BNNSActivationFunction function;
	float alpha, beta;
	int32_t iscale, ioffset, ishift;
	const int32_t *iscale_per_channel, *ioffset_per_channel, *ishift_per_channel;
} BNNSActivation;

typedef struct {
	size_t x_stride, y_stride;
	size_t x_padding, y_padding;
	size_t k_width, k_height;
	size_t in_channels, out_channels;
	BNNSLayerData weights; /* [out_channels][in_channels][k_height][k_width] */
	BNNSLayerData bias;
	BNNSActivation activation;
} BNNSConvolutionLayerParameters;

typedef struct {
	size_t in_size, out_size;
	BNNSLayerData weights; /* [out_size][in_size] */
	BNNSLayerData bias;
	BNNSActivation activation;
} BNNSFullyConnectedLayerParameters;

typedef struct {
	size_t x_stride, y_stride;
	size_t x_padding, y_padding;
	size_t k_width, k_height;
	size_t in_channels, out_channels;
	BNNSPoolingFunction pooling_function;
	BNNSLayerData bias;
	BNNSActivation activation;
} BNNSPoolingLayerParameters;

typedef struct {
	uint32_t flags;
	size_t n_threads;
	BNNSAlloc alloc_memory;
	BNNSFree free_memory;
} BNNSFilterParameters;

/* Creation returns NULL when the descriptors are inconsistent or unsupported. */
BNNSFilter BNNSFilterCreateConvolutionLayer(const BNNSImageStackDescriptor *in_desc, const BNNSImageStackDescriptor *out_desc, const BNNSConvolutionLayerParameters *layer_params, const BNNSFilterParameters *filter_params);
BNNSFilter BNNSFilterCreateFullyConnectedLayer(const BNNSVectorDescriptor *in_desc, const BNNSVectorDescriptor *out_desc, const BNNSFullyConnectedLayerParameters *layer_params, const BNNSFilterParameters *filter_params);
BNNSFilter BNNSFilterCreatePoolingLayer(const BNNSImageStackDescriptor *in_desc, const BNNSImageStackDescriptor *out_desc, const BNNSPoolingLayerParameters *layer_params, const BNNSFilterParameters *filter_params);
BNNSFilter BNNSFilterCreateVectorActivationLayer(const BNNSVectorDescriptor *in_desc, const BNNSVectorDescriptor *out_desc, const BNNSActivation *activation, const BNNSFilterParameters *filter_params);

/* 0 on success, -1 on failure. Strides count elements, not bytes. */
int BNNSFilterApply(BNNSFilter filter, const void *in, void *out);
int BNNSFilterApplyBatch(BNNSFilter filter, size_t batch_size, const void *in, size_t in_stride, void *out, size_t out_stride);
void BNNSFilterDestroy(BNNSFilter filter);

#ifdef __cplusplus
}
#endif

#endif
