/* SPDX-License-Identifier: GPL-2.0 */
/* uITRON error codes returned by the VOS API (ER). */
#ifndef _VOS_ERROR_NO_H_
#define _VOS_ERROR_NO_H_

#define E_OK		0	/* success */
#define E_SYS		(-5)	/* system error */
#define E_NOMEM		(-10)	/* out of memory */
#define E_NOSPT		(-17)	/* not supported */
#define E_INOSPT	(-18)
#define E_RSFN		(-20)
#define E_RSATR		(-24)
#define E_PAR		(-33)	/* bad parameter */
#define E_ID		(-35)	/* bad object id */
#define E_NOEXS		(-52)	/* object does not exist */
#define E_OBJ		(-63)	/* bad object state */
#define E_MACV		(-65)
#define E_OACV		(-66)
#define E_CTX		(-69)	/* wrong context */
#define E_QOVR		(-73)
#define E_DLT		(-81)	/* object deleted while waiting */
#define E_TMOUT		(-85)	/* poll failed or timed out */
#define E_RLWAI		(-86)	/* wait interrupted */

#define VOS_MAX_ERRNO			4095
#define VOS_IS_ERR_VALUE(x)		((unsigned long)(void *)(x) >= (unsigned long)-VOS_MAX_ERRNO)
#define VOS_ERR_PTR(e)			((void *)(e))
#define VOS_PTR_ERR(ptr)		((long)(ptr))
#define VOS_IS_ERR(ptr)			VOS_IS_ERR_VALUE((unsigned long)(ptr))
#define VOS_IS_ERR_OR_NULL(ptr)		((!(ptr)) || VOS_IS_ERR_VALUE((unsigned long)(ptr)))

#endif /* _VOS_ERROR_NO_H_ */
